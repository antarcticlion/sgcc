#!/usr/bin/env python3
"""x86 DOS 16-bit full memory model test suite (tiny/small/compact/medium/large/huge).

Verifies MZ header structure, --disasm, macro definitions, and (when --run-mz is provided)
executes compiled .COM/.EXE binaries on the 8086 DOS MZ emulator (tests/hwtest/run_mz.c).
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile

from memcopy_src import MEMCOPY_BIG_C, MEMCOPY_C

MODELS = ("tiny", "small", "compact", "medium", "large", "huge")
SHORTHAND = {
    "tiny": "-mt",
    "small": "-ms",
    "compact": "-mc",
    "medium": "-mm",
    "large": "-ml",
    "huge": "-mh",
}


def verify_mz_header(path, model, check):
    with open(path, "rb") as f:
        d = f.read()
    check(len(d) >= 32 and d[:2] == b"MZ", f"{model}: MZ signature")
    cblp, cp, nrel, hpar = struct.unpack_from("<HHHH", d, 2)
    minalloc, maxalloc, ss, sp = struct.unpack_from("<HHHH", d, 10)
    ip, cs, lfarlc = struct.unpack_from("<HHH", d, 20)
    total = cp * 512 - ((512 - cblp) if cblp else 0)
    check(total == len(d), f"{model}: MZ total size {total} == {len(d)}")
    check(lfarlc == 28 and hpar * 16 >= 28 + nrel * 4,
          f"{model}: MZ header size ({hpar*16}B) fits {nrel} relocs")
    check(nrel >= 1, f"{model}: has >= 1 MZ relocations (got {nrel})")
    if "small" in model:
        check(nrel == 1 and cs == 0xFFF0 and ip == 0x100 and sp == 0xFFFE,
              f"small: legacy MZ entry cs={cs:#x} ip={ip:#x} sp={sp:#x} nrel={nrel}")
    else:
        check(cs == 0 and ip == 0, f"{model}: multi-seg MZ entry cs={cs:#x} ip={ip:#x}")
        check(maxalloc == 0xFFFF, f"{model}: maxalloc == 0xFFFF")


COMMON_C = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <setjmp.h>

typedef struct { int a; long b; char c; } Pair;

static Pair make_pair(int x, long y, char z) {
    Pair p;
    p.a = x;
    p.b = y;
    p.c = z;
    return p;
}

static long sum_pair(Pair p) {
    return (long)p.a + p.b + (long)p.c;
}

static int fn_add(int a, int b) { return a + b; }
static int fn_mul(int a, int b) { return a * b; }
static int (*g_ops[2])(int, int) = { fn_add, fn_mul };

static int apply(int (*f)(int, int), int x, int y) {
    return f(x, y);
}

static int fib(int n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}

static long vsum(int n, ...) {
    va_list ap;
    long total = 0;
    va_start(ap, n);
    for (int i = 0; i < n; i++) {
        int k = va_arg(ap, int);
        if (k == 1) total += va_arg(ap, int);
        else if (k == 2) total += va_arg(ap, long);
        else if (k == 3) {
            const char *s = va_arg(ap, const char *);
            total += (long)strlen(s);
        }
    }
    va_end(ap);
    return total;
}

static jmp_buf g_jb;
static int jmp_test(int x) {
    int r = setjmp(g_jb);
    if (r == 0) {
        longjmp(g_jb, x + 7);
    }
    return r;
}

static char g_buf[32];
static const char *g_msg = "hello";

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    int exp_ptr =
#if defined(__FAR_DATA__)
        4;
#else
        2;
#endif
    if (sizeof(void *) != (size_t)exp_ptr) return 10;
    if (sizeof(size_t) != (size_t)exp_ptr) return 11;
    if (sizeof(ptrdiff_t) != (size_t)exp_ptr) return 12;
    if (sizeof(uintptr_t) != (size_t)exp_ptr) return 13;

    /* 16/32-bit arith + div/mod + shift */
    long a = 100000L, b = -7L;
    long q = a / b, r = a % b;
    unsigned long sh = (0x12345678UL >> 5) ^ (0x1234UL << 13);

    /* struct value pass/return/assign */
    Pair p = make_pair(10, 200000L, 5);
    Pair p2;
    p2 = p;
    long ps = sum_pair(p2);

    /* function pointers (direct, global table, indirect callback) */
    int fp_r = apply(g_ops[0], 7, 8) + apply(g_ops[1], 6, 9);

    /* strings & memcpy/memset/memcmp */
    strcpy(g_buf, g_msg);
    char lbuf[32];
    memcpy(lbuf, g_buf, 6);
    int cmp0 = strcmp(lbuf, "hello");
    int cmp1 = memcmp(lbuf, "hellp", 5);
    memset(lbuf, 'Z', 4);
    lbuf[4] = 0;

    /* switch (32-bit) */
    int sw = 0;
    switch (ps) {
        case 200014L: sw = 1; break;
        case 200015L: sw = 42; break;
        default: sw = 99; break;
    }

    /* varargs + setjmp/longjmp */
    long vs = vsum(3, 1, 100, 2, 50000L, 3, "abcdef");
    int jr = jmp_test(15);

    printf("P=%d Q=%ld R=%ld SH=%lx PS=%ld FP=%d F=%d S=%s C=%d,%d SW=%d V=%ld J=%d\n",
           (int)sizeof(void *), q, r, sh, ps, fp_r, fib(10), lbuf, cmp0, cmp1 < 0 ? -1 : 1,
           sw, vs, jr);
    return 0;
}
'''

MULTI_CODE_C = r'''
#include <stdio.h>

/* 12 distinct functions that will be spread across multiple code segments
 * when SGCC_X86_CSEG_LIMIT is small or when code exceeds 64KB. */
static int f0(int x) { return x + 1; }
static int f1(int x) { return f0(x) + 2; }
static int f2(int x) { return f1(x) + 3; }
static int f3(int x) { return f2(x) + 4; }
static int f4(int x) { return f3(x) + 5; }
static int f5(int x) { return f4(x) + 6; }
static int f6(int x) { return f5(x) + 7; }
static int f7(int x) { return f6(x) + 8; }
static int f8(int x) { return f7(x) + 9; }
static int f9(int x) { return f8(x) + 10; }

static int (*tab[4])(int) = { f0, f3, f6, f9 };

static int call_cb(int (*fn)(int), int v) {
    return fn(v);
}

int main(void) {
    int s = 0;
    for (int i = 0; i < 4; i++) s += call_cb(tab[i], i * 10);
    /* f0(0)=1, f3(10)=20, f6(20)=48, f9(30)=85 -> sum = 154 */
    printf("MC=%d\n", s);
    return (s == 154) ? 0 : 1;
}
'''

MULTI_DATA_C = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* >140KB combined static data + BSS across multiple 64KB segments */
static unsigned char d1[24000] = { 11, 22, 33, 44 };
static unsigned char d2[24000] = { 55, 66, 77, 88 };
static unsigned char d3[24000] = { 99, 101, 102, 103 };
static unsigned char b1[32000];
static unsigned char b2[32000];
static unsigned char b3[32000];

static unsigned char *p_d2 = &d2[2];
static unsigned char *p_b3 = &b3[1000];

int main(void) {
    /* Verify BSS is zero-initialized across all segments */
    if (b1[0] != 0 || b1[31999] != 0) return 1;
    if (b2[0] != 0 || b2[31999] != 0) return 2;
    if (b3[0] != 0 || b3[31999] != 0) return 3;

    /* Verify initialized data & static far pointer relocations */
    if (d1[0] != 11 || d1[3] != 44) return 4;
    if (d2[0] != 55 || *p_d2 != 77) return 5;
    if (d3[0] != 99 || d3[3] != 103) return 6;

    /* Write and read back across all 6 arrays (distinct segments) */
    d1[23999] = 0xA1;
    d2[23999] = 0xB2;
    d3[23999] = 0xC3;
    b1[31999] = 0xD4;
    b2[31999] = 0xE5;
    *p_b3 = 0x77;
    b3[31999] = 0xF6;
    if (d1[23999] != 0xA1 || d2[23999] != 0xB2 || d3[23999] != 0xC3 ||
        b1[31999] != 0xD4 || b2[31999] != 0xE5 || b3[1000] != 0x77 ||
        b3[31999] != 0xF6) return 7;

    /* Far pointer diff & compare within array */
    unsigned char *q0 = &b2[100];
    unsigned char *q1 = &b2[25100];
    if ((q1 - q0) != 25000L) return 8;
    if (!(q0 < q1) || (q1 < q0) || (q0 == q1)) return 9;

    /* Far heap: malloc + calloc + realloc + free across >90KB */
    unsigned char *m1 = (unsigned char *)malloc(30000UL);
    unsigned char *m2 = (unsigned char *)calloc(15000UL, 2UL);
    unsigned char *m3 = (unsigned char *)malloc(30000UL);
    if (!m1 || !m2 || !m3) return 10;
    if (m2[0] != 0 || m2[29999] != 0) return 11;
    memset(m1, 0x3C, 30000UL);
    memcpy(m3, m1, 30000UL);
    if (memcmp(m1, m3, 30000UL) != 0) return 12;
    m1[12345] = 0x5A;
    if (memcmp(m1, m3, 30000UL) == 0) return 13;

    /* Free and coalesce, then realloc */
    free(m2);
    unsigned char *m4 = (unsigned char *)realloc(m1, 40000UL);
    if (!m4) return 14;
    if (m4[0] != 0x3C || m4[12345] != 0x5A || m4[29999] != 0x3C) return 15;
    free(m4);
    free(m3);

    printf("MD=OK\n");
    return 0;
}
'''

HUGE_C = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Single objects > 64KB (only legal in huge model!) */
static unsigned char big_bss[100000];
static unsigned char big_init[75000] = { 1, 2, 3, 4 };
static long big_longs[20000]; /* 80,000 bytes */

/* Huge struct with member beyond 64KB offset */
typedef struct {
    unsigned char pad[70000];
    int tail;
} HugeStruct;
static HugeStruct g_hs;

/* Static pointer initialized with >64KB addend */
static unsigned char *p_init_70k = big_init + 70000L;

int main(void) {
    /* 1. Verify 100KB BSS is zeroed across the 64KB boundary */
    if (big_bss[0] != 0 || big_bss[65535L] != 0 ||
        big_bss[65536L] != 0 || big_bss[99999L] != 0) return 1;

    /* 2. Write & read across 64KB boundary with normalized huge pointer arithmetic */
    big_bss[0] = 0x11;
    big_bss[65535L] = 0x22;
    big_bss[65536L] = 0x33;
    big_bss[99999L] = 0x44;
    if (big_bss[0] != 0x11 || big_bss[65535L] != 0x22 ||
        big_bss[65536L] != 0x33 || big_bss[99999L] != 0x44) return 2;

    /* 3. Huge pointer add / sub / diff / compare across >64KB */
    unsigned char *p0 = &big_bss[0];
    unsigned char *p1 = p0 + 70000L;
    *p1 = 0xAB;
    if (big_bss[70000L] != 0xAB) return 3;
    unsigned char *p2 = p1 - 4464L; /* 65536 */
    if (*p2 != 0x33) return 4;
    if ((p1 - p0) != 70000L) return 5;
    if ((p0 - p1) != -70000L) return 6;
    if (!(p0 < p2 && p2 < p1) || (p1 <= p2)) return 7;

    /* 4. Single 75KB initialized array + static pointer with 70KB addend */
    if (big_init[0] != 1 || big_init[3] != 4 || big_init[70000L] != 0) return 8;
    *p_init_70k = 0xCD;
    if (big_init[70000L] != 0xCD) return 9;

    /* 5. Single 80KB array of 4-byte longs (index > 16384 crosses 64KB!) */
    big_longs[0] = 0x11223344L;
    big_longs[16383] = 0x55667788L;
    big_longs[16384] = 0x12345678L;
    big_longs[19999] = -987654321L;
    if (big_longs[0] != 0x11223344L || big_longs[16383] != 0x55667788L ||
        big_longs[16384] != 0x12345678L || big_longs[19999] != -987654321L) return 10;
    if ((&big_longs[19999] - &big_longs[0]) != 19999L) return 11;

    /* 6. Huge struct member beyond 64KB offset */
    HugeStruct *hp = &g_hs;
    if (hp->tail != 0) return 17;
    g_hs.tail = 12345;
    if (hp->tail != 12345) return 18;
    hp->tail = -5432;
    if (g_hs.tail != -5432) return 19;

    /* 7. Single 80KB malloc + 80KB memset/memcpy/memcmp across 64KB boundary */
    unsigned char *h1 = (unsigned char *)malloc(80000UL);
    unsigned char *h2 = (unsigned char *)calloc(40000UL, 2UL);
    if (!h1 || !h2) return 12;
    if (h2[0] != 0 || h2[65536L] != 0 || h2[79999L] != 0) return 13;
    memset(h1, 0x5A, 80000UL);
    h1[65535L] = 0x12;
    h1[65536L] = 0x34;
    h1[79999L] = 0x99;
    memcpy(h2, h1, 80000UL);
    if (memcmp(h1, h2, 80000UL) != 0) return 14;
    if (h2[0] != 0x5A || h2[65535L] != 0x12 || h2[65536L] != 0x34 || h2[79999L] != 0x99) return 15;
    h2[70000L] = 0x00;
    if (memcmp(h1, h2, 80000UL) == 0) return 16;
    free(h1);
    free(h2);

    printf("HUGE=OK\n");
    return 0;
}
'''

SOFT_STDIO_C = r'''
#include <stdio.h>
#include <stddef.h>

int main(void) {
    char buf[64];
    size_t sz = (size_t)sizeof(void *);
    char a[10];
    ptrdiff_t df = &a[9] - &a[2];
    snprintf(buf, sizeof(buf), "[%04d|%-4s|%zu|%td]", 42, "hi", sz, df);
    printf("%s\n", buf);
    return 0;
}
'''

FPU_C = r'''
double g_d = 3.5;
int main(void) {
    double x = g_d * 2.0 + 1.25;
    float f = (float)(x - 0.25);
    return (f > 7.9f && f < 8.1f) ? 0 : 1;
}
'''

TOO_BIG_C = r'''
static unsigned char arr[70000];
int main(void) { return arr[0]; }
'''


# 分割コンパイル（-c とリンク）: 初期化子の番地・関数ポインタ・同名の static・errno と signal の共有
OBJ_H = r"""
struct P { int k; const char *nm; int (*fn)(int, int); long v; float d; };
extern struct P tab[3]; extern int shared[5]; extern const char *names[]; extern long cnt; extern int zarr[300];
int add(int, int); int mul(int, int); float scale(float, int); void fill(int *p, int n);
int apply(int (*f)(int, int), int a, int b); int setbad(void); char *dupstr(const char *);
"""
OBJ_A = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include "a.h"
static int sub(int a, int b) { return a - b; }
static int (*ops[])(int, int) = {add, sub, mul};
int *mid = &shared[2];
static int loc[40], hit;
static void on(int s) { hit = s; }
int main(void) {
  int i, e; long t = 0; char *s;
  for (i = 0; i < 3; i++) printf("%d %s %d %ld %d\n", tab[i].k, tab[i].nm, tab[i].fn(7, 3), tab[i].v, (int)(tab[i].d * 8));
  for (i = 0; i < 3; i++) printf("%d ", ops[i](9, 4));
  printf("%d %d\n", *mid, mid[-1]);
  fill(zarr, 300); fill(loc, 40);
  for (i = 0; i < 300; i++) t += zarr[i];
  for (i = 0; i < 40; i++) t += loc[i];
  printf("%ld %ld %s %d\n", t, cnt, names[1], (int)strlen(names[2]));
  printf("%d %d %d\n", apply(add, 3, 4), apply(sub, 3, 4), (int)(scale(1.25f, 3) * 64));
  s = dupstr("hello"); printf("%s\n", s); free(s);
  errno = 0; signal(SIGTERM, on); e = setbad();
  printf("%d %d %d\n", e, errno, hit == SIGTERM);
  return 3;
}
"""
OBJ_B = r"""
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include "a.h"
struct P tab[3] = {{1, "one", add, 100000L, 1.5f}, {2, "two", mul, -5L, 2.25f}, {3, "three", add, 7L, -3.125f}};
int shared[5] = {10, 20, 30, 40, 50}; const char *names[] = {"x", "yy", "zzz"}; long cnt; int zarr[300];
static int loc = 5;
static int sub(int a, int b) { return a * 100 + b; }
int add(int a, int b) { cnt++; return a + b; }
int mul(int a, int b) { cnt += 2; return a * b; }
float scale(float d, int n) { while (n--) d *= 1.5f; return d + loc + sub(0, 1); }
void fill(int *p, int n) { int i; for (i = 0; i < n; i++) p[i] = i; }
int apply(int (*f)(int, int), int a, int b) { return f(a, b); }
int setbad(void) { raise(SIGTERM); errno = 33; return 7; }
char *dupstr(const char *s) { char *p = malloc(strlen(s) + 1); strcpy(p, s); return p; }
"""
OBJ_OUT = ("1 one 10 100000 12\n2 two 21 -5 18\n3 three 10 7 -25\n13 5 36 30 20\n45630 7 yy 3\n"
           "7 -1 654\nhello\n7 33 1\n")
OBJ_HUGE_A = r"""
#include <stdio.h>
extern char A[40000], B[40000], H[100000L]; extern long HI[20000], *hp; extern char *pb;
int main(void) { long i, t = 0;
  for (i = 0; i < 40000L; i++) { A[i] = (char)i; B[i] = (char)(i >> 8); }
  for (i = 0; i < 100000L; i++) H[i] = (char)(i >> 9);
  for (i = 0; i < 100000L; i++) t += (unsigned char)H[i];
  printf("%ld %ld %ld %ld %d\n", t, HI[0], HI[19999], *hp, (unsigned char)*pb); return 0; }
"""
OBJ_HUGE_B = r"""
char A[40000], B[40000], H[100000L]; long HI[20000] = {11, [19999] = 22, [19000] = 33}; long *hp = &HI[19000];
char *pb = &B[39999u];
"""


def object_tests(sgcc, run_mz, td, check):
    src = {"a.h": OBJ_H, "oa.c": OBJ_A, "ob.c": OBJ_B, "ha.c": OBJ_HUGE_A, "hb.c": OBJ_HUGE_B,
           "copies.c": MEMCOPY_C, "copybig.c": MEMCOPY_BIG_C}
    for n, t in src.items():
        with open(os.path.join(td, n), "w", encoding="utf-8") as f:
            f.write(t)

    def cc(*a):
        return subprocess.run([sgcc, *a], capture_output=True, text=True, cwd=td)

    def run(name, exe, out, rc):
        if run_mz:
            r = subprocess.run([run_mz, os.path.join(td, exe)], capture_output=True, text=True, timeout=60)
            check((r.returncode, r.stdout) == (rc, out), f"{name}: rc={r.returncode} out={r.stdout!r}")

    for model in MODELS:
        ext = "com" if model == "tiny" else "exe"
        for opt in ("-O0", "-Os"):
            r = cc("--target=x86", f"--model={model}", opt, "copies.c", "-o", "c." + ext)
            check(r.returncode == 0, f"copies {model} {opt}: {r.stderr.strip()}")
            if r.returncode == 0:
                run(f"copies {model} {opt}", "c." + ext, "copies ok\n", 0)
        for opt in ("-O0", "-Os"):
            if opt == "-O0" and model in ("tiny", "small", "compact"):
                continue  # 近いコードの 64KB に近いので -Os だけ
            m = ["--target=x86", f"--model={model}", opt]
            for s in ("oa", "ob"):
                r = cc(*m, "-c", s + ".c", "-o", s + ".o")
                check(r.returncode == 0, f"-c {model} {opt} {s}: {r.stderr.strip()}")
            r = cc("oa.o", "ob.o", "-o", "o." + ext)
            check(r.returncode == 0, f"link {model} {opt}: {r.stderr.strip()}")
            if r.returncode == 0:
                run(f"objects {model} {opt}", "o." + ext, OBJ_OUT, 3)
            r = cc(*m, "oa.c", "ob.o", "-o", "m." + ext)
            check(r.returncode == 0, f".c + .o {model} {opt}: {r.stderr.strip()}")
            r = cc(*m, "oa.c", "ob.c", "-o", "m." + ext)
            check(r.returncode == 0, f"two .c files {model} {opt}: {r.stderr.strip()}")
            if r.returncode == 0:
                run(f"two .c files {model} {opt}", "m." + ext, OBJ_OUT, 3)
    r = cc("--target=x86-exe", "--model=huge", "copybig.c", "-o", "big.exe")
    check(r.returncode == 0, f"copies over 64 KB, huge: {r.stderr.strip()}")
    if r.returncode == 0:
        run("copies over 64 KB, huge", "big.exe", "0000\n", 0)
    for s in ("ha", "hb"):
        r = cc("--target=x86-exe", "--model=huge", "-c", s + ".c", "-o", s + ".o")
        check(r.returncode == 0, f"-c huge {s}: {r.stderr.strip()}")
    r = cc("ha.o", "hb.o", "-o", "h.exe")
    check(r.returncode == 0, f"link huge objects: {r.stderr.strip()}")
    if r.returncode == 0:
        run("huge objects", "h.exe", "9715680 11 22 33 156\n", 0)
    cc("--target=x86-exe", "-c", "oa.c", "-o", "sa.o")
    for what, objs, msg in (("mixed models", ["sa.o", "hb.o"], "mismatch"), ("no main", ["hb.o"], "main() is not defined"),
                            ("duplicate", ["ha.o", "hb.o", "hb.o"], "duplicate symbol"), ("undefined", ["ha.o"], "undefined reference")):
        r = cc(*objs, "-o", "x.exe")
        check(r.returncode != 0 and msg in r.stderr, f"objects refused ({what}): {r.stderr.strip()!r}")
    r = cc("--target=x86-ne", "-c", "oa.c", "-o", "x.o")
    check(r.returncode != 0 and "does not support -c" in r.stderr, "x86-ne -c refused")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", required=True)
    ap.add_argument("--run-mz", default=None)
    args = ap.parse_args()

    sgcc = os.path.abspath(args.sgcc)
    run_mz = os.path.abspath(args.run_mz) if args.run_mz else None

    ok = 0
    ng = 0

    def check(cond, msg):
        nonlocal ok, ng
        if cond:
            ok += 1
        else:
            ng += 1
            print(f"FAIL: {msg}", file=sys.stderr)

    with tempfile.TemporaryDirectory(prefix="sgcc_x86_models_") as td:
        common_c = os.path.join(td, "common.c")
        with open(common_c, "w", encoding="utf-8") as f:
            f.write(COMMON_C)
        mc_c = os.path.join(td, "mc.c")
        with open(mc_c, "w", encoding="utf-8") as f:
            f.write(MULTI_CODE_C)
        md_c = os.path.join(td, "md.c")
        with open(md_c, "w", encoding="utf-8") as f:
            f.write(MULTI_DATA_C)
        huge_c = os.path.join(td, "huge.c")
        with open(huge_c, "w", encoding="utf-8") as f:
            f.write(HUGE_C)
        toobig_c = os.path.join(td, "toobig.c")
        with open(toobig_c, "w", encoding="utf-8") as f:
            f.write(TOO_BIG_C)

        # 1. Common suite across all 6 models x (-O0, -Os)
        for model in MODELS:
            ext = ".com" if model == "tiny" else ".exe"
            ptr_sz = 4 if model in ("compact", "large", "huge") else 2
            exp_line = f"P={ptr_sz} Q=-14285 R=5 SH=2d722b3 PS=200015 FP=69 F=55 S=ZZZZ C=0,-1 SW=42 V=50106 J=22\n"
            for opt in ("-O0", "-Os"):
                out_p = os.path.join(td, f"common_{model}_{opt[1:]}{ext}")
                r = subprocess.run([sgcc, "--target=x86", f"--model={model}", opt, common_c, "-o", out_p],
                                   capture_output=True, text=True)
                check(r.returncode == 0, f"common {model} {opt} compile: {r.stderr.strip()}")
                if r.returncode != 0:
                    continue
                if model != "tiny":
                    verify_mz_header(out_p, f"{model}/{opt}", check)
                    rd = subprocess.run([sgcc, "--disasm", out_p], capture_output=True, text=True)
                    check(rd.returncode == 0 and "MZ .EXE disassembly" in rd.stdout,
                          f"{model} {opt} --disasm")
                if run_mz:
                    rr = subprocess.run([run_mz, out_p], capture_output=True, text=True)
                    check(rr.returncode == 0 and rr.stdout == exp_line,
                          f"common {model} {opt} run: rc={rr.returncode} got={rr.stdout!r} exp={exp_line!r}")

            # Shorthand -mt/-ms/-mc/-mm/-ml/-mh check
            sh_out = os.path.join(td, f"sh_{model}{ext}")
            r_sh = subprocess.run([sgcc, "--target=x86", SHORTHAND[model], common_c, "-o", sh_out],
                                  capture_output=True, text=True)
            check(r_sh.returncode == 0, f"shorthand {SHORTHAND[model]} ({model}): {r_sh.stderr.strip()}")

        # 2. Multi-code-segment forced split test (medium / large / huge)
        env_mc = os.environ.copy()
        env_mc["SGCC_X86_CSEG_LIMIT"] = "256"
        for model in ("medium", "large", "huge"):
            out_p = os.path.join(td, f"mc_{model}.exe")
            r = subprocess.run([sgcc, "--target=x86", f"--model={model}", mc_c, "-o", out_p],
                               capture_output=True, text=True, env=env_mc)
            check(r.returncode == 0, f"multi-cseg {model} compile: {r.stderr.strip()}")
            if r.returncode == 0:
                verify_mz_header(out_p, f"mc-{model}", check)
                if run_mz:
                    rr = subprocess.run([run_mz, out_p], capture_output=True, text=True)
                    check(rr.returncode == 0 and rr.stdout == "MC=154\n",
                          f"multi-cseg {model} run: rc={rr.returncode} out={rr.stdout!r}")

        # 3. Genuine >64KB code test (natural segment split without env override)
        big_code_lines = ["#include <stdio.h>\n"]
        for i in range(65):
            big_code_lines.append(f"static int bf_{i}(int x) {{\n")
            big_code_lines.append("  volatile int a = x;\n")
            for k in range(35):
                big_code_lines.append(f"  a = (a + {k + 1}) ^ {i + k};\n")
            big_code_lines.append("  return a;\n}\n")
        big_code_lines.append("int main(void) {\n  int s = 0;\n")
        for i in range(65):
            big_code_lines.append(f"  s ^= bf_{i}({i});\n")
        big_code_lines.append('  printf("BC=%d\\n", s);\n  return 0;\n}\n')
        bc_c = os.path.join(td, "bigcode.c")
        with open(bc_c, "w", encoding="utf-8") as f:
            f.write("".join(big_code_lines))
        bc_ref = None
        for model in ("medium", "large", "huge"):
            out_p = os.path.join(td, f"bc_{model}.exe")
            r = subprocess.run([sgcc, "--target=x86", f"--model={model}", bc_c, "-o", out_p],
                               capture_output=True, text=True)
            check(r.returncode == 0, f">64KB code {model} compile: {r.stderr.strip()}")
            if r.returncode == 0:
                check(os.path.getsize(out_p) > 65536,
                      f">64KB code {model} size={os.path.getsize(out_p)} > 65536")
                verify_mz_header(out_p, f"bc-{model}", check)
                if run_mz:
                    rr = subprocess.run([run_mz, out_p], capture_output=True, text=True)
                    check(rr.returncode == 0 and rr.stdout.startswith("BC="),
                          f">64KB code {model} run: rc={rr.returncode} out={rr.stdout!r}")
                    if bc_ref is None:
                        bc_ref = rr.stdout
                    else:
                        check(rr.stdout == bc_ref, f">64KB code {model} matches {bc_ref!r} vs {rr.stdout!r}")

        # 4. Multi-data-segment (>140KB data+BSS) + far heap test (compact / large / huge)
        for model in ("compact", "large", "huge"):
            out_p = os.path.join(td, f"md_{model}.exe")
            r = subprocess.run([sgcc, "--target=x86", f"--model={model}", md_c, "-o", out_p],
                               capture_output=True, text=True)
            check(r.returncode == 0, f"multi-data {model} compile: {r.stderr.strip()}")
            if r.returncode == 0:
                check(os.path.getsize(out_p) > 72000,
                      f"multi-data {model} file size={os.path.getsize(out_p)} > 72000")
                verify_mz_header(out_p, f"md-{model}", check)
                if run_mz:
                    rr = subprocess.run([run_mz, out_p], capture_output=True, text=True)
                    check(rr.returncode == 0 and rr.stdout == "MD=OK\n",
                          f"multi-data {model} run: rc={rr.returncode} out={rr.stdout!r}")

        # 5. Single >64KB object rejected in compact/large, accepted & executed in huge
        for model in ("compact", "large"):
            r = subprocess.run([sgcc, "--target=x86", f"--model={model}", toobig_c,
                                "-o", os.path.join(td, f"tb_{model}.exe")],
                               capture_output=True, text=True)
            check(r.returncode != 0 and "huge" in r.stderr,
                  f">64KB object rejected in {model}: {r.stderr.strip()}")

        huge_exe = os.path.join(td, "huge_test.exe")
        r = subprocess.run([sgcc, "--target=x86", "--model=huge", huge_c, "-o", huge_exe],
                           capture_output=True, text=True)
        check(r.returncode == 0, f"huge >64KB objects compile: {r.stderr.strip()}")
        if r.returncode == 0:
            verify_mz_header(huge_exe, "huge-big", check)
            if run_mz:
                rr = subprocess.run([run_mz, huge_exe], capture_output=True, text=True)
                check(rr.returncode == 0 and rr.stdout == "HUGE=OK\n",
                      f"huge >64KB objects run: rc={rr.returncode} out={rr.stdout!r}")

        # 6. Soft stdio (snprintf + width + %zu/%td) across all 6 models
        soft_c = os.path.join(td, "soft_io.c")
        with open(soft_c, "w", encoding="utf-8") as f:
            f.write(SOFT_STDIO_C)
        for model in MODELS:
            ext = ".com" if model == "tiny" else ".exe"
            ptr_sz = 4 if model in ("compact", "large", "huge") else 2
            out_p = os.path.join(td, f"soft_{model}{ext}")
            r = subprocess.run([sgcc, "--target=x86", f"--model={model}", soft_c, "-o", out_p],
                               capture_output=True, text=True)
            check(r.returncode == 0, f"soft_stdio {model} compile: {r.stderr.strip()}")
            if r.returncode == 0 and run_mz:
                rr = subprocess.run([run_mz, out_p], capture_output=True, text=True)
                exp = f"[0042|hi  |{ptr_sz}|7]\n"
                check(rr.returncode == 0 and rr.stdout == exp,
                      f"soft_stdio {model} run: rc={rr.returncode} got={rr.stdout!r} exp={exp!r}")

        # 7. x87 FPU (286/287) compile & MZ check across all 6 models
        fpu_c = os.path.join(td, "fpu.c")
        with open(fpu_c, "w", encoding="utf-8") as f:
            f.write(FPU_C)
        for model in MODELS:
            ext = ".com" if model == "tiny" else ".exe"
            out_p = os.path.join(td, f"fpu_{model}{ext}")
            r = subprocess.run([sgcc, "--target=x86", "--cpu=286", "--fpu=287",
                                f"--model={model}", fpu_c, "-o", out_p],
                               capture_output=True, text=True)
            check(r.returncode == 0, f"fpu {model} compile: {r.stderr.strip()}")
            if r.returncode == 0 and model != "tiny":
                verify_mz_header(out_p, f"fpu-{model}", check)

        # 9. -c とリンク
        # 一部だけの初期化（残りを 0 で埋める memset の大きさは size_t の幅で渡す）
        src_init = os.path.join(td, "init.c")
        with open(src_init, "w") as f:
            f.write("struct S { int x, y; long l; int a[3]; };\n"
                    "struct S mk(int v) { struct S s = { v, 2, 70000L + v, { v, v * 2 } }; return s; }\n"
                    "int main(void) { struct S a = mk(3), b = { 1 }; int z[40] = { 5 }, k = a.x;\n"
                    "  return (k ? a : b).a[1] + (k ? b : a).y + (b = a).a[0] + z[0] + z[39] + (a.l == 70003L) + a.a[2]; }\n")
        for model in MODELS:
            tgt = "x86" if model == "tiny" else "x86-exe"
            for opt in ("-O0", "-Os"):
                out_p = os.path.join(td, "init" + (".com" if model == "tiny" else ".exe"))
                r = subprocess.run([sgcc, f"--target={tgt}", f"--model={model}", opt, src_init, "-o", out_p], capture_output=True, text=True)
                check(r.returncode == 0, f"partial init --model={model} {opt} builds {r.stderr.strip()[:120]}")
                if r.returncode == 0 and run_mz:
                    rr = subprocess.run([run_mz, out_p], capture_output=True, text=True, timeout=60)
                    check(rr.returncode == 15, f"partial init --model={model} {opt} runs (rc={rr.returncode})")

        object_tests(sgcc, run_mz, td, check)

        # 8. Unknown memory model rejected
        r_bad = subprocess.run([sgcc, "--target=x86", "--model=bogus", common_c,
                                "-o", os.path.join(td, "bad.exe")],
                               capture_output=True, text=True)
        check(r_bad.returncode != 0, "unknown --model=bogus rejected")

    print(f"test_sgcc_x86_models: {ok} OK, {ng} NG")
    return 0 if ng == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
