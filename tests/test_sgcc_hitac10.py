#!/usr/bin/env python3
'''sgcc の HITAC 10（16-bit 32KW/64KB ビッグエンディアン H10X）ホスト試験。

    python3 scripts/test_sgcc_hitac10.py [--h10run <path>] [--h10asm <path>] [--h10-src <dir>]

ホスト版 sgcc（--target=hitac10）で --cpu=ext / --cpu=basic × -O0 / -O1 / -Os の
実行ファイル・-S アセンブリ（h10asm 往復）・-c ELF32 オブジェクト・分割リンク（-T/-Map/-d）を生成し、HITAC 10 エミュレータ（h10run）で
実行して標準出力および終了 AC 値をホスト gcc (-std=c99 -funsigned-char -fno-builtin) と照合する。
'''
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sgcc_elf_check

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SGCC_DIR = os.path.join(REPO, "src")
INC_DIR = os.path.join(REPO, "sdk", "sgx", "include")
SGCC_SRCS = [
    os.path.join(SGCC_DIR, f) for f in (
        "sgcc_main.c", "sgcc_pp.c", "sgcc_lex.c", "sgcc_type.c",
        "sgcc_parse.c", "sgcc_soft.c", "sgcc_target.c", "sgcc_target_defs.c", "sgcc_link.c",
        "target_m33.c", "target_x86.c", "target_i386.c", "target_x86_64.c", "target_6502.c", "target_6809.c", "target_vax.c",
        "target_z80.c", "target_68000.c", "target_cray1.c", "target_agc.c", "target_s370.c", "target_hitac10.c",
        "cray1/cray1_asm.c", "disasm/fdisasm.c",
    )
]


def build_h10_tools(h10_src, out_dir):
    h10run = os.path.join(out_dir, "h10run")
    h10asm = os.path.join(out_dir, "h10asm")
    cflags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-O2",
              "-DHITAC10_HOST_CLI=1", f"-I{os.path.join(h10_src, 'include')}"]
    subprocess.run(
        ["gcc"] + cflags + [
            os.path.join(h10_src, "src", s)
            for s in ("h10run_main.c", "h10_hal.c", "h10_cpu.c", "h10_tty.c", "h10_bin.c", "h10_disasm.c")
        ] + ["-o", h10run], check=True)
    subprocess.run(
        ["gcc"] + cflags + [
            os.path.join(h10_src, "src", s)
            for s in ("h10asm_main.c", "h10_hal.c", "h10_bin.c")
        ] + ["-o", h10asm], check=True)
    return h10run, h10asm


def resolve_h10_tools(args, tmp):
    h10run = args.h10run or os.environ.get("H10RUN") or shutil.which("h10run")
    h10asm = args.h10asm or os.environ.get("H10ASM") or shutil.which("h10asm")
    if h10run and h10asm:
        return h10run, h10asm
    h10_src = args.h10_src or os.environ.get("H10_SRC")
    if not h10_src:
        for cand in (
            os.path.join(os.path.dirname(REPO), "hitac10-sgx"),
            os.path.join(REPO, "tools", "hitac10-sgx"),
            os.path.join(REPO, "hitac10-sgx"),
        ):
            if os.path.isdir(os.path.join(cand, "src")):
                h10_src = cand
                break
    if h10_src and os.path.isdir(os.path.join(h10_src, "src")):
        return build_h10_tools(h10_src, tmp)
    sys.stderr.write("test_sgcc_hitac10: h10run/h10asm not found; pass --h10run/--h10asm or --h10-src\n")
    sys.exit(2)


def run_host_gcc(tmp, c_src, stdin_bytes=b"", use_putint_shim=True):
    hc = os.path.join(tmp, "host_ref.c")
    he = os.path.join(tmp, "host_ref")
    shim = "#include <stdio.h>\n"
    if use_putint_shim:
        shim += 'static void _h_putint(int v){ printf("%d", v); }\n'
    src = c_src
    if use_putint_shim:
        src = re.sub(r"void\s+putint\s*\(\s*int\s*\)\s*;", "#define putint _h_putint", src)
    with open(hc, "w", encoding="utf-8") as f:
        f.write(shim + src)
    subprocess.run(
        ["gcc", "-std=c99", "-funsigned-char", "-fno-builtin", "-O2", hc, "-lm", "-o", he],
        check=True)
    r = subprocess.run([he], input=stdin_bytes, capture_output=True)
    return r.stdout, r.returncode


CASES = [
    ("c01_arith16_32_ctrl", 0x5A, True, b"", [], r'''
void putint(int);
int putchar(int);

static int fib(int n) { return n <= 1 ? n : fib(n - 1) + fib(n - 2); }

int main(void) {
    int a = -17, b = 5;
    long x = 100000L, y = -7L;
    int s = 0, i;
    for (i = 0; i < 10; ++i) {
        if (i == 3) continue;
        if (i == 7) break;
        s += i;
    }
    int sw = 0;
    switch (x + 1L) {
        case 100000L: sw = 1; break;
        case 100001L: sw = 10; /* fallthrough */
        case 100002L: sw += 5; break;
        default:      sw = 99; break;
    }
    putint(a / b); putchar(' ');
    putint(a % b); putchar(' ');
    putint((int)((x * 3L - 50000L) / y + 35700L)); putchar(' ');
    putint(fib(10)); putchar(' ');
    putint(s); putchar(' ');
    putint(sw); putchar('\n');
    return 0x5A;
}
'''),
    ("c02_struct_va_atexit", 0x3C, True, b"", [], r'''
#include <stdarg.h>
#include <stdlib.h>
void putint(int);
int putchar(int);
int puts(const char *);

struct Item { char tag; int a; long b; };

static struct Item make_item(char t, int a, long b) {
    struct Item it;
    it.tag = t; it.a = a + 3; it.b = b * 2L - 100L;
    return it;
}

static long eval_item(struct Item it) { return (long)it.a + it.b; }

static int sum_va(int n, ...) {
    va_list ap;
    int s = 0, i;
    va_start(ap, n);
    for (i = 0; i < n; ++i) s += va_arg(ap, int);
    va_end(ap);
    return s;
}

static void h1(void) { putchar('1'); }
static void h2(void) { putchar('2'); }

int main(void) {
    atexit(h1);
    atexit(h2);
    struct Item it = make_item('H', 7, 50000L);
    putchar(it.tag); putchar(' ');
    putint((int)(eval_item(it) - 99900L)); putchar(' ');
    putint(sum_va(4, 10, 20, -5, 17)); putchar('\n');
    exit(0x3C);
    return 0;
}
'''),
    ("c03_tty_putint_edge", 0x47, True, b"ABQ", [], r'''
void putint(int);
int putchar(int);
int getchar(void);
int puts(const char *);

int main(void) {
    int ch;
    puts("TTY");
    while ((ch = getchar()) != 'Q') {
        putchar(ch + 1);
    }
    putchar('\n');
    int mn = -32768;
    putint(mn); putchar(' ');
    putint(mn + 1); putchar(' ');
    putint(-1); putchar(' ');
    putint(0); putchar(' ');
    putint(32767); putchar('\n');
    return 0x47;
}
'''),
    ("c04_string_h", 0x04, True, b"", [], r'''
#include <string.h>
void putint(int);
int putchar(int);
int puts(const char *);

int main(void) {
    char buf[32];
    strcpy(buf, "hello");
    strcat(buf, ", ");
    strncat(buf, "HITAC10!!!", 7);
    puts(buf);

    char ov[16];
    strcpy(ov, "0123456789");
    memmove(ov + 2, ov, 6);
    puts(ov);
    memmove(ov, ov + 2, 6);
    puts(ov);

    char z[8];
    memset(z, 'Q', 8);
    strncpy(z + 1, "xy", 5);
    putint((int)strlen(buf)); putchar(' ');
    putint(strcmp("abc", "abd") < 0); putchar(' ');
    putint(memcmp("\x00\x80", "\x00\x7F", 2) > 0); putchar(' ');
    putint(z[0] == 'Q' && z[1] == 'x' && z[3] == 0 && z[5] == 0 && z[6] == 'Q'); putchar('\n');

    char tok[20];
    strcpy(tok, "a,b;c,d");
    char *t = strtok(tok, ",;");
    int cnt = 0;
    while (t) { puts(t); cnt++; t = strtok(NULL, ",;"); }
    return cnt;
}
'''),
    ("c05_override_fnptr", 0x09, False, b"", [], r'''
int putchar(int);

unsigned int strlen(const char *s) { (void)s; return 77; }
int strcmp(const char *a, const char *b) { (void)a; (void)b; return 88; }
void putint(int v) { putchar('#'); putchar('0' + (v & 7)); }

static int dead_code(int x) { return x * 99; }

int main(void) {
    void (*fi)(int) = putint;
    fi((int)strlen("x"));
    fi(strcmp("a", "b"));
    putchar('\n');
    return 9;
}
'''),
    ("c06_ll64_fp_complex", 0x64, True, b"", [], r'''
#include <math.h>
void putint(int);
int putchar(int);

int main(void) {
    long long a = 1000000000000LL;
    long long q = a / 97LL;
    long long r = (-a) % 97LL;
    double sq = sqrt(2.0);
    _Complex double c = (3.0 + 4.0i) * (1.0 - 2.0i);
    putint((int)(q % 10000LL)); putchar(' ');
    putint((int)r); putchar(' ');
    putint((int)(sq * 10000.0)); putchar(' ');
    putint((int)__real__ c); putchar(' ');
    putint((int)__imag__ c); putchar('\n');
    return 0x64;
}
'''),
    ("c07_stdio_printf", 0x4C, False, b"", [], r'''
#include <stdio.h>

int main(void) {
    char buf[64];
    long long sll = -1234567890123LL;
    double pi = 3.14159265;
    int n = snprintf(buf, sizeof(buf), "[%-4s:%04d:%X:%lld]", "H10", -42, 0xBEEFu, sll);
    printf("%d:%s\n", n, buf);
    printf("PI=%.4f U=%u %%\n", pi, 65000u);
    return 0x4C;
}
'''),
]



def run_host_gcc_multi(tmp, c_files, use_putint_shim=True):
    he = os.path.join(tmp, "host_ref_multi")
    patched = []
    for idx, cf in enumerate(c_files):
        txt = open(cf, encoding="utf-8").read()
        shim = "#include <stdio.h>\n" if use_putint_shim else ""
        if use_putint_shim:
            shim += 'static void _h_putint(int v){ printf("%d", v); }\n'
            txt = re.sub(r"void\s+putint\s*\(\s*int\s*\)\s*;", "#define putint _h_putint", txt)
        p = os.path.join(tmp, f"href_m_{idx}.c")
        with open(p, "w", encoding="utf-8") as f:
            f.write(shim + txt)
        patched.append(p)
    subprocess.run(
        ["gcc", "-std=c99", "-funsigned-char", "-fno-builtin", "-O2", *patched, "-lm", "-o", he],
        check=True)
    r = subprocess.run([he], capture_output=True)
    return r.stdout, r.returncode


def check_h10_run(h10run, bin_p, cpu, exp_out, exp_ac, check, label, max_steps=40000000):
    cmd = [h10run, "-m", str(max_steps)] + (["--basic"] if cpu == "basic" else []) + [bin_p]
    rr = subprocess.run(cmd, capture_output=True)
    check(rr.returncode == 0 and rr.stdout == exp_out,
          f"{label} stdout: rc={rr.returncode} exp={exp_out!r} got={rr.stdout!r} err={rr.stderr!r}")
    cmd_r = [h10run, "-r", "-m", str(max_steps)] + (["--basic"] if cpu == "basic" else []) + [bin_p]
    rr2 = subprocess.run(cmd_r, capture_output=True)
    tail = rr2.stdout[len(exp_out):].decode("utf-8", errors="replace")
    m = re.search(r"AC=([0-9A-F]{4})", tail)
    check(bool(m) and int(m.group(1), 16) == (exp_ac & 0xFFFF),
          f"{label} AC: exp={exp_ac & 0xFFFF:04X} tail={tail!r}")


def run_elf_and_link_tests(tmp, sgcc, h10run, check):
    ed = os.path.join(tmp, "elf_link")
    os.makedirs(ed, exist_ok=True)

    # 1. -c ELF32 structure verification via sgcc_elf_check.py (ext/basic x -O0/-Os)
    mod_a_c = os.path.join(ed, "mod_a.c")
    with open(mod_a_c, "w", encoding="utf-8") as f:
        f.write(r"""
#include <string.h>
extern int ext_fn(int x);
extern int ext_var;
int g_init = 0x1234;
int g_bss;
static int s_priv = 77;
__attribute__((section(".mysec"))) int g_custom = 0x5678;
static int dead_helper(int v) { return v * 99; }
static int live_helper(int v) { return v + s_priv; }
int (*g_fnptr_arr[2])(int) = { live_helper, ext_fn };
const char *g_msg = "HITAC10-ELF";
int compute(int a) {
    int r = live_helper(a) + ext_fn(a + ext_var) + g_init + g_bss + g_custom;
    return r + (int)strlen(g_msg);
}
""")
    for cpu, exp_flags in (("ext", 0), ("basic", 1)):
        for opt in ("-O0", "-Os"):
            op = os.path.join(ed, f"mod_a_{cpu}_{opt[1:]}.o")
            rc = subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", opt, "-c", mod_a_c, "-o", op],
                                capture_output=True, text=True)
            check(rc.returncode == 0, f"elf -c mod_a ({cpu} {opt}): {rc.stderr}")
            if rc.returncode != 0:
                continue
            elf = sgcc_elf_check.load(op)
            hdr = elf["header"]
            check(elf["endian"] == "big" and hdr["type"] == 1 and
                  hdr["machine"] == 0x4810 and hdr["flags"] == exp_flags,
                  f"elf header ({cpu} {opt}): {elf['endian']} {hdr}")
            snames = [s["name"] for s in elf["sections"]]
            check(all(x in snames for x in (".text", ".rodata", ".data", ".mysec", ".bss")),
                  f"elf sections ({cpu} {opt}): {snames}")
            smap = {s["name"]: s for s in elf["symbols"] if s["name"]}
            check(smap.get("compute", {}).get("bind") == 1 and smap.get("compute", {}).get("type") == 2 and
                  smap.get("live_helper", {}).get("bind") == 0 and smap.get("g_custom", {}).get("sec") == ".mysec",
                  f"elf defined syms ({cpu} {opt})")
            check("dead_helper" not in smap and "strtok" not in smap,
                  f"elf dead static pruning ({cpu} {opt})")
            check(all(smap.get(u, {}).get("sec") == "UND" and smap.get(u, {}).get("bind") == 1
                      for u in ("ext_fn", "ext_var", "strlen")),
                  f"elf UND syms ({cpu} {opt})")
            relas = elf["relas"]
            text_r = {(r["sym_name"], r["type"]) for r in relas.get(".text", [])}
            data_r = {(r["sym_name"], r["type"]) for r in relas.get(".data", [])}
            even_ok = all((r["offset"] % 2) == 0 and r["type"] in (1, 2, 3)
                          for rl in relas.values() for r in rl)
            check(even_ok and ("ext_fn", 1) in text_r and ("strlen", 1) in text_r and
                  ("ext_var", 3) in text_r and ("live_helper", 3) in data_r and ("ext_fn", 3) in data_r,
                  f"elf relas ({cpu} {opt})")

    bss_only_c = os.path.join(ed, "only_bss.c")
    bss_only_o = os.path.join(ed, "only_bss.o")
    with open(bss_only_c, "w", encoding="utf-8") as f:
        f.write("int shared_buf[8];\n")
    rb = subprocess.run([sgcc, "--target=hitac10", "-c", bss_only_c, "-o", bss_only_o],
                        capture_output=True, text=True)
    check(rb.returncode == 0 and sgcc_elf_check.load(bss_only_o)["section"][".bss"]["size"] == 16,
          f"elf bss-only object: {rb.stderr}")

    # 2. 3-file split link + ELF auto-detect + -Map + --disasm-out + mixed .o/.c + -d
    f_math = os.path.join(ed, "mod_math.c")
    f_data = os.path.join(ed, "mod_data.c")
    f_main = os.path.join(ed, "mod_main.c")
    with open(f_math, "w", encoding="utf-8") as f:
        f.write(r"""
struct Vec { int x; long y; };
extern int g_scale;
extern int g_bss_counter;
static int helper(int v) { return v * 3 + 1; }
int math_add_scaled(int a, int b) { g_bss_counter += 1; return helper(a + b) * g_scale; }
long math_muldiv32(long a, long b, long d) { return (a * b) / d; }
struct Vec make_vec(int x, long y) { struct Vec v; v.x = helper(x); v.y = y + 100000L; return v; }
""")
    with open(f_data, "w", encoding="utf-8") as f:
        f.write(r"""
#include <string.h>
extern int math_add_scaled(int a, int b);
int g_scale = 2;
int g_bss_counter;
int g_bss_arr[4];
static int helper(int v) { return v + 50; }
int (*g_ops[2])(int, int);
static int sub_op(int a, int b) { return helper(a) - b; }
const char *g_banner = "SPLIT-H10";
void init_ops(void) { g_ops[0] = math_add_scaled; g_ops[1] = sub_op; g_bss_arr[2] = (int)strlen(g_banner); }
int (*g_const_tbl[2])(int, int) = { math_add_scaled, sub_op };
""")
    with open(f_main, "w", encoding="utf-8") as f:
        f.write(r"""
#include <string.h>
void putint(int);
int putchar(int);
int puts(const char *);
struct Vec { int x; long y; };
extern int math_add_scaled(int a, int b);
extern long math_muldiv32(long a, long b, long d);
extern struct Vec make_vec(int x, long y);
extern void init_ops(void);
extern int g_bss_counter;
extern int g_bss_arr[4];
extern int (*g_ops[2])(int, int);
extern int (*g_const_tbl[2])(int, int);
extern const char *g_banner;
int main(void) {
    void (*fn_putint)(int) = putint;
    int b0 = g_bss_counter + g_bss_arr[0] + g_bss_arr[3];
    init_ops();
    int r1 = g_ops[0](4, 5);
    int r2 = g_ops[1](10, 7);
    int r3 = g_const_tbl[0](1, 2);
    int r4 = g_const_tbl[1](20, 5);
    long d32 = math_muldiv32(100000L, 3L, 7L);
    struct Vec v = make_vec(6, d32);
    puts(g_banner);
    fn_putint(b0); putchar(' ');
    putint(r1); putchar(' ');
    putint(r2); putchar(' ');
    putint(r3); putchar(' ');
    putint(r4); putchar(' ');
    putint(g_bss_counter); putchar(' ');
    putint(g_bss_arr[2]); putchar(' ');
    putint(v.x); putchar(' ');
    putint((int)(v.y - 140000L)); putchar('\n');
    return 0x6B;
}
""")
    exp_split, rc_split = run_host_gcc_multi(ed, [f_math, f_data, f_main], use_putint_shim=True)
    check(rc_split == 0x6B, f"split host rc {rc_split} == 0x6B")

    for opt in ("-O0", "-O1", "-Os"):
        for cpu in ("ext", "basic"):
            om = os.path.join(ed, f"math_{opt[1:]}_{cpu}.o")
            od = os.path.join(ed, f"data_{opt[1:]}_{cpu}.o")
            on = os.path.join(ed, f"main_{opt[1:]}_{cpu}.o")
            bp = os.path.join(ed, f"split_{opt[1:]}_{cpu}.bin")
            mp = os.path.join(ed, f"split_{opt[1:]}_{cpu}.map")
            dp = os.path.join(ed, f"split_{opt[1:]}_{cpu}.dis")
            ok_c = True
            for sf, of in ((f_math, om), (f_data, od), (f_main, on)):
                r = subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", opt, "-c", sf, "-o", of],
                                   capture_output=True, text=True)
                if r.returncode != 0:
                    ok_c = False
                    check(False, f"split -c {sf} {opt} {cpu}: {r.stderr}")
            if not ok_c:
                continue
            rl = subprocess.run([sgcc, om, od, on, "-Map", mp, "--disasm-out", dp, "-o", bp],
                                capture_output=True, text=True)
            check(rl.returncode == 0, f"split link {opt} {cpu}: {rl.stderr}")
            if rl.returncode == 0:
                check_h10_run(h10run, bp, cpu, exp_split, 0x6B, check, f"split {opt} {cpu}")
                mtxt = open(mp, encoding="utf-8").read()
                dtxt = open(dp, encoding="utf-8").read()
                check("sgcc hitac10 link map" in mtxt and "math_add_scaled" in mtxt, f"split map {opt} {cpu}")
                check("; sgcc hitac10 linked H10X disassembly" in dtxt and "; <main>" in dtxt and "; <putint>" in dtxt,
                      f"split disasm-out {opt} {cpu}")

    # Mixed .o + .c link without --target
    for cpu in ("ext", "basic"):
        mb = os.path.join(ed, f"mixed_{cpu}.bin")
        rm = subprocess.run([sgcc, os.path.join(ed, f"math_Os_{cpu}.o"),
                             os.path.join(ed, f"data_Os_{cpu}.o"), f_main, "-Os", "-o", mb],
                            capture_output=True, text=True)
        check(rm.returncode == 0, f"mixed .o+.c link ({cpu}): {rm.stderr}")
        if rm.returncode == 0:
            check_h10_run(h10run, mb, cpu, exp_split, 0x6B, check, f"mixed .o+.c ({cpu})")

    # -d disassembly on .o ELF and linked H10X .bin
    rd_o = subprocess.run([sgcc, "-d", os.path.join(ed, "math_Os_ext.o")], capture_output=True, text=True)
    check(rd_o.returncode == 0 and "; sgcc hitac10 object disassembly:" in rd_o.stdout and
          "R_H10_WORD16" in rd_o.stdout and "R_H10_AUTO16" in rd_o.stdout and "math_add_scaled:" in rd_o.stdout,
          f"-d .o disasm: {rd_o.stderr}")
    rd_b = subprocess.run([sgcc, "-d", os.path.join(ed, "split_Os_ext.bin")], capture_output=True, text=True)
    check(rd_b.returncode == 0 and "; sgcc hitac10 linked H10X disassembly:" in rd_b.stdout and
          "HLT" in rd_b.stdout and "BAL   ,I" in rd_b.stdout,
          f"-d H10X disasm: {rd_b.stderr}")

    # 3. Cross-file user override of built-ins
    f_ovra = os.path.join(ed, "ovr_a.c")
    f_ovrb = os.path.join(ed, "ovr_b.c")
    with open(f_ovra, "w", encoding="utf-8") as f:
        f.write("int putchar(int); void putint(int); unsigned int strlen(const char *);\n"
                "int main(void){ putint((int)strlen(\"hello\")); putchar('\\n'); return 0x11; }\n")
    with open(f_ovrb, "w", encoding="utf-8") as f:
        f.write("int putchar(int); unsigned int strlen(const char *s){ (void)s; return 5; }\n"
                "void putint(int v){ putchar('['); putchar('0' + v); putchar(']'); }\n")
    for cpu in ("ext", "basic"):
        oa = os.path.join(ed, f"ovra_{cpu}.o")
        ob = os.path.join(ed, f"ovrb_{cpu}.o")
        bo = os.path.join(ed, f"ovr_{cpu}.bin")
        do = os.path.join(ed, f"ovr_{cpu}.dis")
        subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", "-Os", "-c", f_ovra, "-o", oa], check=True)
        subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", "-Os", "-c", f_ovrb, "-o", ob], check=True)
        ro = subprocess.run([sgcc, oa, ob, "--disasm-out", do, "-o", bo], capture_output=True, text=True)
        check(ro.returncode == 0, f"cross-file builtin override link ({cpu}): {ro.stderr}")
        if ro.returncode == 0:
            check_h10_run(h10run, bo, cpu, b"[5]\n", 0x11, check, f"cross-file override ({cpu})")
            check(open(do, encoding="utf-8").read().count("; <putint>") == 1,
                  f"cross-file override single <putint> ({cpu})")

    # 4. Split <runtime> auto-synthesis (ll64 + double + <math.h> + _Complex + <stdio.h>)
    f_ll = os.path.join(ed, "rt_ll.c")
    f_fp = os.path.join(ed, "rt_fp.c")
    f_mn = os.path.join(ed, "rt_main.c")
    with open(f_ll, "w", encoding="utf-8") as f:
        f.write(r"""
long long ll_compute(long long a, long long b) {
    long long q = a / 97LL;
    long long r = (-a) % 97LL;
    return q + b * 3LL + r;
}
unsigned long long ull_shift(unsigned long long x) {
    return ((x << 12) >> 8) ^ 0x00FF00FF00FF00FFULL;
}
""")
    with open(f_fp, "w", encoding="utf-8") as f:
        f.write(r"""
#include <math.h>
double fp_compute(double x, double y) {
    return sqrt(x) * y + (floor(-2.3) + ceil(-2.3));
}
_Complex double cplx_mul(_Complex double a, _Complex double b) { return a * b; }
""")
    with open(f_mn, "w", encoding="utf-8") as f:
        f.write(r"""
#include <stdio.h>
extern long long ll_compute(long long a, long long b);
extern unsigned long long ull_shift(unsigned long long x);
extern double fp_compute(double x, double y);
extern _Complex double cplx_mul(_Complex double a, _Complex double b);
int main(void) {
    long long v = ll_compute(1000000000000LL, -123456789LL);
    unsigned long long u = ull_shift(0x0123456789ABCDEFULL);
    double d = fp_compute(2.0, 10.0);
    _Complex double c = cplx_mul(3.0 + 4.0i, 1.0 - 2.0i);
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "V=%lld U=%llX", v, u);
    printf("%d:%s\n", n, buf);
    printf("D=%.4f C=(%d,%d)\n", d, (int)__real__ c, (int)__imag__ c);
    return 0x6C;
}
""")
    exp_rt, rc_rt = run_host_gcc_multi(ed, [f_ll, f_fp, f_mn], use_putint_shim=False)
    check(rc_rt == 0x6C, f"split <runtime> host rc {rc_rt} == 0x6C")
    for opt in ("-O0", "-Os"):
        for cpu in ("ext", "basic"):
            o1 = os.path.join(ed, f"rll_{opt[1:]}_{cpu}.o")
            o2 = os.path.join(ed, f"rfp_{opt[1:]}_{cpu}.o")
            o3 = os.path.join(ed, f"rmn_{opt[1:]}_{cpu}.o")
            bp = os.path.join(ed, f"rt_{opt[1:]}_{cpu}.bin")
            for sf, of in ((f_ll, o1), (f_fp, o2), (f_mn, o3)):
                subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", opt, "-c", sf, "-o", of], check=True)
            rl = subprocess.run([sgcc, o1, o2, o3, opt, "-o", bp], capture_output=True, text=True)
            check(rl.returncode == 0, f"split <runtime> link ({opt} {cpu}): {rl.stderr}")
            if rl.returncode == 0:
                check_h10_run(h10run, bp, cpu, exp_rt, 0x6C, check, f"split <runtime> ({opt} {cpu})")

    # 5. -T linker script tests (multi-file ENTRY/.mysec, single-file -T, split <runtime> + FILL, error guards)
    ld_multi = os.path.join(ed, "custom.ld")
    with open(ld_multi, "w", encoding="utf-8") as f:
        f.write(r"""
ENTRY(custom_entry)
MEMORY { RAM (rwx) : ORIGIN = 0x0600, LENGTH = 0xC000 }
SECTIONS {
    .text 0x0600 : { *(.text .text.*) } > RAM
    .mysec 0x2000 : { _mysec_start = .; *(.mysec) _mysec_end = .; } > RAM
    .rodata : { *(.rodata .rodata.*) } > RAM
    .data : { *(.data .data.*) } > RAM
    .bss : { *(.bss .bss.*) } > RAM
}
""")
    f_ld1 = os.path.join(ed, "ld1.c")
    f_ld2 = os.path.join(ed, "ld2.c")
    f_lds = os.path.join(ed, "lds.c")
    with open(f_ld1, "w", encoding="utf-8") as f:
        f.write('__attribute__((section(".mysec"))) unsigned int g_magic[2] = { 0x1234u, 0x5678u };\n'
                'int g_bss_zero;\n'
                'int get_magic_sum(void) { return (int)(g_magic[0] + g_magic[1] + (unsigned int)g_bss_zero); }\n')
    with open(f_ld2, "w", encoding="utf-8") as f:
        f.write('void putint(int); int putchar(int);\n'
                'extern unsigned int g_magic[2]; extern char _mysec_start[]; extern char _mysec_end[];\n'
                'extern int get_magic_sum(void);\n'
                'int custom_entry(void) {\n'
                '    unsigned int a = (unsigned int)g_magic, s = (unsigned int)_mysec_start, e = (unsigned int)_mysec_end;\n'
                '    putint((int)a); putchar(\' \'); putint((int)s); putchar(\' \');\n'
                '    putint((int)(e - s)); putchar(\' \'); putint(get_magic_sum()); putchar(\'\\n\');\n'
                '    return (a == 0x2000u && s == 0x2000u && (e - s) == 4u) ? 0x77 : 1;\n'
                '}\n')
    with open(f_lds, "w", encoding="utf-8") as f:
        f.write('void putint(int); int putchar(int);\n'
                '__attribute__((section(".mysec"))) unsigned int s_tag = 0x0042u;\n'
                'extern char _mysec_start[];\n'
                'int custom_entry(void) {\n'
                '    unsigned int p = (unsigned int)&s_tag, st = (unsigned int)_mysec_start;\n'
                '    putint((int)p); putchar(\' \'); putint((int)st); putchar(\' \'); putint((int)s_tag); putchar(\'\\n\');\n'
                '    return (p == 0x2000u && st == 0x2000u) ? 0x42 : 1;\n'
                '}\n')

    ld_fill = os.path.join(ed, "rt_fill.ld")
    with open(ld_fill, "w", encoding="utf-8") as f:
        f.write(r"""
MEMORY { RAM (rwx) : ORIGIN = 0x0500, LENGTH = 0xD000 }
SECTIONS {
    .text 0x0500 : { *(.text .text.*) } > RAM
    .rodata : { *(.rodata .rodata.*) } > RAM
    .myfill 0x4800 : { _fill_start = .; *(.myfill) . = . + 4; _fill_end = .; } > RAM =0x55
    .data : { *(.data .data.*) } > RAM
    .bss : { *(.bss .bss.*) } > RAM
}
""")
    f_fa = os.path.join(ed, "fa.c")
    f_fb = os.path.join(ed, "fb.c")
    with open(f_fa, "w", encoding="utf-8") as f:
        f.write('__attribute__((section(".myfill"))) unsigned int g_fval = 0x1122u;\n'
                'long long ll_double(long long x) { return x * 2LL + 1LL; }\n')
    with open(f_fb, "w", encoding="utf-8") as f:
        f.write('#include <stdio.h>\n'
                'extern unsigned int g_fval; extern unsigned char _fill_start[]; extern unsigned char _fill_end[];\n'
                'extern long long ll_double(long long x);\n'
                'int main(void) {\n'
                '    long long v = ll_double(5000000000LL);\n'
                '    printf("V=%lld A=%04X G=%02X SZ=%u\\n", v, (unsigned int)&g_fval, _fill_start[2], (unsigned int)(_fill_end - _fill_start));\n'
                '    return 0x55;\n'
                '}\n')

    for cpu in ("ext", "basic"):
        o1 = os.path.join(ed, f"ld1_{cpu}.o")
        o2 = os.path.join(ed, f"ld2_{cpu}.o")
        bp = os.path.join(ed, f"ld_multi_{cpu}.bin")
        mp = os.path.join(ed, f"ld_multi_{cpu}.map")
        subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", "-Os", "-c", f_ld1, "-o", o1], check=True)
        subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", "-Os", "-c", f_ld2, "-o", o2], check=True)
        rl = subprocess.run([sgcc, o1, o2, "-T", ld_multi, "-Map", mp, "-o", bp], capture_output=True, text=True)
        check(rl.returncode == 0, f"-T multi link ({cpu}): {rl.stderr}")
        if rl.returncode == 0:
            check_h10_run(h10run, bp, cpu, b"8192 8192 4 26796\n", 0x77, check, f"-T multi ({cpu})")
            check("0x00002000" in open(mp, encoding="utf-8").read(), f"-T multi map ({cpu})")

        bps = os.path.join(ed, f"ld_single_{cpu}.bin")
        rs = subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", "-Os", "-T", ld_multi, f_lds, "-o", bps],
                            capture_output=True, text=True)
        check(rs.returncode == 0, f"-T single link ({cpu}): {rs.stderr}")
        if rs.returncode == 0:
            check_h10_run(h10run, bps, cpu, b"8192 8192 66\n", 0x42, check, f"-T single ({cpu})")

        ofa = os.path.join(ed, f"fa_{cpu}.o")
        ofb = os.path.join(ed, f"fb_{cpu}.o")
        bpf = os.path.join(ed, f"rt_fill_{cpu}.bin")
        subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", "-Os", "-c", f_fa, "-o", ofa], check=True)
        subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", "-Os", "-c", f_fb, "-o", ofb], check=True)
        rf = subprocess.run([sgcc, ofa, ofb, "-Os", "-T", ld_fill, "-o", bpf], capture_output=True, text=True)
        check(rf.returncode == 0, f"-T <runtime>+FILL link ({cpu}): {rf.stderr}")
        if rf.returncode == 0:
            check_h10_run(h10run, bpf, cpu, b"V=10000000001 A=4800 G=55 SZ=6\n", 0x55, check, f"-T <runtime>+FILL ({cpu})")

    # 6. Link & -T error diagnostics
    f_d1 = os.path.join(ed, "d1.c")
    f_d2 = os.path.join(ed, "d2.c")
    f_un = os.path.join(ed, "un.c")
    f_mn0 = os.path.join(ed, "mn0.c")
    with open(f_d1, "w", encoding="utf-8") as f: f.write("int dup_v = 1; int main(void){ return dup_v; }\n")
    with open(f_d2, "w", encoding="utf-8") as f: f.write("int dup_v = 2;\n")
    with open(f_un, "w", encoding="utf-8") as f: f.write("extern int no_sym(void); int main(void){ return no_sym(); }\n")
    with open(f_mn0, "w", encoding="utf-8") as f: f.write("int main(void){ return 0; }\n")
    o_d1 = os.path.join(ed, "d1.o")
    o_d2 = os.path.join(ed, "d2.o")
    o_un = os.path.join(ed, "un.o")
    subprocess.run([sgcc, "--target=hitac10", "-c", f_d1, "-o", o_d1], check=True)
    subprocess.run([sgcc, "--target=hitac10", "-c", f_d2, "-o", o_d2], check=True)
    subprocess.run([sgcc, "--target=hitac10", "-c", f_un, "-o", o_un], check=True)

    r_dup = subprocess.run([sgcc, o_d1, o_d2, "-o", os.path.join(ed, "e1.bin")], capture_output=True, text=True)
    check(r_dup.returncode != 0 and "duplicate" in r_dup.stderr.lower(), f"err duplicate: {r_dup.stderr}")
    r_mix = subprocess.run([sgcc, os.path.join(ed, "math_Os_ext.o"), os.path.join(ed, "main_Os_basic.o"),
                            "-o", os.path.join(ed, "e2.bin")], capture_output=True, text=True)
    check(r_mix.returncode != 0 and "mismatch" in r_mix.stderr.lower(), f"err cpu mismatch: {r_mix.stderr}")
    r_cpu = subprocess.run([sgcc, "--target=hitac10", "--cpu=basic",
                            os.path.join(ed, "math_Os_ext.o"), os.path.join(ed, "data_Os_ext.o"),
                            os.path.join(ed, "main_Os_ext.o"), "-o", os.path.join(ed, "e3.bin")],
                           capture_output=True, text=True)
    check(r_cpu.returncode != 0 and "conflict" in r_cpu.stderr.lower(), f"err --cpu conflict: {r_cpu.stderr}")
    r_und = subprocess.run([sgcc, o_un, "-o", os.path.join(ed, "e4.bin")], capture_output=True, text=True)
    check(r_und.returncode != 0 and "undefined" in r_und.stderr.lower(), f"err undefined: {r_und.stderr}")
    r_nom = subprocess.run([sgcc, o_d2, "-o", os.path.join(ed, "e5.bin")], capture_output=True, text=True)
    check(r_nom.returncode != 0 and "main" in r_nom.stderr.lower(), f"err missing main: {r_nom.stderr}")

    ld_ovl = os.path.join(ed, "bad_ovl.ld")
    ld_ovf = os.path.join(ed, "bad_ovf.ld")
    with open(ld_ovl, "w", encoding="utf-8") as f: f.write("SECTIONS { .text 0x0200 : { *(.text) } }\n")
    with open(ld_ovf, "w", encoding="utf-8") as f: f.write("SECTIONS { .text 0xFF80 : { *(.text) } }\n")
    r_ovl = subprocess.run([sgcc, "--target=hitac10", "-T", ld_ovl, f_mn0, "-o", os.path.join(ed, "e6.bin")],
                           capture_output=True, text=True)
    check(r_ovl.returncode != 0 and "overlap" in r_ovl.stderr.lower(), f"err -T overlap: {r_ovl.stderr}")
    r_ovf = subprocess.run([sgcc, "--target=hitac10", "-T", ld_ovf, f_mn0, "-o", os.path.join(ed, "e7.bin")],
                           capture_output=True, text=True)
    check(r_ovf.returncode != 0 and ("overflow" in r_ovf.stderr.lower() or "stack" in r_ovf.stderr.lower()),
          f"err -T stack overflow: {r_ovf.stderr}")



def run_tinybasic_and_algo_tests(tmp, sgcc, h10run, check, ex_dir_arg=None):
    ex_dir = ex_dir_arg
    if not ex_dir:
        for cand in (
            os.path.join(REPO, "examples", "hitac10_tinybasic"),
            os.path.join(os.path.dirname(REPO), "examples", "hitac10_tinybasic"),
        ):
            if os.path.isdir(cand):
                ex_dir = cand
                break
    if not ex_dir:
        ex_dir = os.path.join(REPO, "examples", "hitac10_tinybasic")
    tb_c = os.path.join(ex_dir, "tinybasic.c")
    bas_dir = os.path.join(ex_dir, "bas")
    c_dir = os.path.join(ex_dir, "c")
    check(os.path.isfile(tb_c), f"tinybasic.c exists: {tb_c}")
    if not os.path.isfile(tb_c):
        return

    td = os.path.join(tmp, "tinybasic")
    os.makedirs(td, exist_ok=True)

    # 1. Build host reference TinyBASIC (-Wall -Wextra -Werror)
    tb_host = os.path.join(td, "tb_host")
    rh_cc = subprocess.run(
        ["gcc", "-std=c99", "-funsigned-char", "-Wall", "-Wextra", "-Werror", "-O2", tb_c, "-o", tb_host],
        capture_output=True, text=True)
    check(rh_cc.returncode == 0, f"tinybasic host gcc compile: {rh_cc.stderr}")
    if rh_cc.returncode != 0:
        return

    # 2. Compile tinybasic.c for HITAC 10 (-O0/-Os x ext/basic) and enforce < 8K words (8192W)
    tb_bins = {}
    for opt in ("-O0", "-Os"):
        for cpu in ("ext", "basic"):
            bp = os.path.join(td, f"tinybasic_{opt[1:]}_{cpu}.bin")
            rc = subprocess.run(
                [sgcc, "--target=hitac10", f"--cpu={cpu}", opt, tb_c, "-o", bp],
                capture_output=True, text=True)
            check(rc.returncode == 0, f"tinybasic sgcc ({opt} {cpu}): {rc.stderr}")
            if rc.returncode == 0:
                words = (os.path.getsize(bp) - 10) // 2
                check(words < 8192, f"tinybasic size ({opt} {cpu}): {words} words < 8192")
                if opt == "-Os":
                    tb_bins[cpu] = bp

    if len(tb_bins) != 2:
        return

    # 3. REPL interactive session test (immediate expr, edit/delete, LIST, RUN, INPUT, CHR, NEW, BYE)
    repl_in = (
        'print 2+3*4, (2+3)*4, -17/5, -17%5\n'
        '10 A = 10 : B = 20\n'
        '30 PRINT "SUM=", A + B : PRINT CHR(65);CHR(66)\n'
        '20 @(3) = A * B : IF @(3) = 200 THEN PRINT "ARR-OK"\n'
        '25 REM dummy\n'
        '25\n'
        '40 GOSUB 100 : PRINT "RET=", C\n'
        '50 INPUT X : PRINT "IN=", X * 2\n'
        '60 END\n'
        '100 C = @(3) + 5 : RETURN\n'
        'LIST\n'
        'RUN\n'
        '-21\n'
        'NEW\n'
        'LIST\n'
        'BYE\n'
    ).encode("ascii")
    rh_repl = subprocess.run([tb_host], input=repl_in, capture_output=True)
    check(rh_repl.returncode == 0 and b"?ERR" not in rh_repl.stdout, "tinybasic REPL host run")

    # 4. Prepare host reference outputs for 6 BASIC programs & compile 6 C programs
    algos = ("shell", "merge", "heap", "quick", "hanoi", "mandel")
    bas_bodies = {}
    jobs = []

    for cpu in ("ext", "basic"):
        cmd = [h10run, "--tty-eof", "04", "-m", "10000000"] + (["--basic"] if cpu == "basic" else []) + [tb_bins[cpu]]
        jobs.append((f"tinybasic REPL ({cpu}) == host", cmd, repl_in, rh_repl.stdout))

    for name in algos:
        bp_src = os.path.join(bas_dir, f"{name}.bas")
        check(os.path.isfile(bp_src), f"{name}.bas exists")
        if not os.path.isfile(bp_src):
            continue
        code = open(bp_src, encoding="utf-8").read()
        session = (code + "RUN\nBYE\n").encode("ascii")
        rh = subprocess.run([tb_host], input=session, capture_output=True)
        out_txt = rh.stdout.decode("ascii", errors="replace")
        check(rh.returncode == 0 and "?ERR" not in out_txt, f"{name}.bas host TinyBASIC run")
        for cpu in ("ext", "basic"):
            cmd = [h10run, "--tty-eof", "04", "-m", "0"] + (["--basic"] if cpu == "basic" else []) + [tb_bins[cpu]]
            jobs.append((f"{name}.bas h10run ({cpu}) == host", cmd, session, rh.stdout))
        if "OK\n" in out_txt and "OK\nBYE\n" in out_txt:
            body = out_txt.split("OK\n", 1)[1].rsplit("OK\nBYE\n", 1)[0]
            bas_bodies[name] = body
            if name == "mandel":
                mlines = body.splitlines()
                ramp16 = set(" .'`:-~=+*o#%&$@")
                check(len(mlines) == 24 and all(len(l) == 80 for l in mlines),
                      f"mandel.bas 80x24 dims: rows={len(mlines)}")
                check(set("".join(mlines)) == ramp16,
                      f"mandel.bas 16 levels: got {len(set(''.join(mlines)))}/16")

    for name in algos:
        cp_src = os.path.join(c_dir, f"{name}.c")
        check(os.path.isfile(cp_src), f"{name}.c exists")
        if not os.path.isfile(cp_src):
            continue
        he = os.path.join(td, f"{name}_host")
        rh_cc = subprocess.run(
            ["gcc", "-std=c99", "-funsigned-char", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
             "-O2", cp_src, "-o", he],
            capture_output=True, text=True)
        check(rh_cc.returncode == 0, f"{name}.c host gcc compile: {rh_cc.stderr}")
        if rh_cc.returncode != 0:
            continue
        rh = subprocess.run([he], capture_output=True)
        check(rh.returncode == 0, f"{name}.c host run")
        if name in bas_bodies:
            check(rh.stdout.decode("ascii", errors="replace") == bas_bodies[name],
                  f"{name}.c host output == {name}.bas output")
        for cpu in ("ext", "basic"):
            bp = os.path.join(td, f"{name}_{cpu}.bin")
            rc = subprocess.run(
                [sgcc, "--target=hitac10", f"--cpu={cpu}", "-Os", cp_src, "-o", bp],
                capture_output=True, text=True)
            check(rc.returncode == 0, f"{name}.c sgcc ({cpu}): {rc.stderr}")
            if rc.returncode != 0:
                continue
            cmd = [h10run, "-m", "0"] + (["--basic"] if cpu == "basic" else []) + [bp]
            jobs.append((f"{name}.c h10run ({cpu}) == host == {name}.bas", cmd, None, rh.stdout))

    # Execute all h10run jobs concurrently (mandel.bas 80x24 ext/basic run in parallel)
    def _run_job(job):
        label, cmd, inp, exp = job
        r10 = subprocess.run(cmd, input=inp, capture_output=True)
        return label, r10.returncode == 0 and r10.stdout == exp, r10.returncode, r10.stderr

    with concurrent.futures.ThreadPoolExecutor(max_workers=min(6, os.cpu_count() or 2)) as ex:
        for label, ok, rc_val, err_val in ex.map(_run_job, jobs):
            check(ok, f"{label}: rc={rc_val} err={err_val!r}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", default=None)
    ap.add_argument("--h10run", default=None)
    ap.add_argument("--h10asm", default=None)
    ap.add_argument("--h10-src", default=None)
    ap.add_argument("--examples-dir", default=None)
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

    with tempfile.TemporaryDirectory(prefix="test_sgcc_h10_") as tmp:
        h10run, h10asm = resolve_h10_tools(args, tmp)

        # Strict compile check on target_hitac10.c
        t_obj = os.path.join(tmp, "target_hitac10_strict.o")
        r_strict = subprocess.run([
            "gcc", "-O1", "-g", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
            "-DSGCC_HOST_TEST", f"-I{SGCC_DIR}", f"-I{INC_DIR}",
            "-c", os.path.join(SGCC_DIR, "target_hitac10.c"), "-o", t_obj,
        ], capture_output=True, text=True)
        check(r_strict.returncode == 0, f"target_hitac10.c strict compile: {r_strict.stderr}")

        if args.sgcc:
            sgcc = os.path.abspath(args.sgcc)
            check(os.path.isfile(sgcc), f"sgcc binary exists: {sgcc}")
        else:
            sgcc = os.path.join(tmp, "sgcc_host")
            r_build = subprocess.run([
                "gcc", "-O1", "-std=c11", "-Wall", "-Wextra", "-Wno-unused-function", "-DSGCC_HOST_TEST",
                f"-I{SGCC_DIR}", f"-I{os.path.join(SGCC_DIR, 'cray1')}",
                f"-I{os.path.join(SGCC_DIR, 'disasm')}", f"-I{os.path.join(SGCC_DIR, 'include')}",
                f"-I{INC_DIR}", *SGCC_SRCS, "-lm", "-o", sgcc,
            ], capture_output=True, text=True)
            check(r_build.returncode == 0, f"sgcc host build: {r_build.stderr}")
            if r_build.returncode != 0:
                sys.exit(1)

        # CLI checks: target aliases + unknown --cpu rejection
        sm_c = os.path.join(tmp, "sm.c")
        with open(sm_c, "w", encoding="utf-8") as f:
            f.write("int main(void){ return 0; }\n")
        for alias in ("hitac10", "h10", "hitac-10", "hitac10-ext"):
            r_al = subprocess.run([sgcc, f"--target={alias}", sm_c, "-o", os.path.join(tmp, f"{alias}.bin")],
                                  capture_output=True, text=True)
            check(r_al.returncode == 0, f"--target={alias} accepted: {r_al.stderr}")
        r_bad = subprocess.run([sgcc, "--target=hitac10", "--cpu=unknown_cpu", sm_c, "-o", os.path.join(tmp, "bad.bin")],
                               capture_output=True, text=True)
        check(r_bad.returncode != 0, "unknown --cpu rejected")

        # 8-bit binary TTY passthrough test (--tty-eof 04)
        bin_c = os.path.join(tmp, "tty8.c")
        with open(bin_c, "w", encoding="utf-8") as f:
            f.write("int getchar(void); int putchar(int); int main(void){ int c; while((c=getchar())!=4) putchar(c); return 0x33; }\n")
        bin_in = bytes([0x00, 0x01, 0x7F, 0x80, 0xA5, 0xFF])
        for cpu in ("ext", "basic"):
            bp = os.path.join(tmp, f"tty8_{cpu}.bin")
            r_c = subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", "-Os", bin_c, "-o", bp],
                                 capture_output=True, text=True)
            check(r_c.returncode == 0, f"tty8 compile ({cpu}): {r_c.stderr}")
            r_r = subprocess.run([h10run, "--tty-eof", "04", "-m", "5000000"] +
                                 (["--basic"] if cpu == "basic" else []) + [bp],
                                 input=bin_in, capture_output=True)
            check(r_r.returncode == 0 and r_r.stdout == bin_in, f"tty8 8-bit passthrough ({cpu})")

        # Differential C99 suite across (-O0, -O1, -Os) x (ext, basic) + -S/h10asm roundtrip
        for name, exp_ac, use_shim, stdin_bytes, extra_args, c_src in CASES:
            c_path = os.path.join(tmp, f"{name}.c")
            with open(c_path, "w", encoding="utf-8") as f:
                f.write(c_src)
            exp_out, host_rc = run_host_gcc(tmp, c_src, stdin_bytes=stdin_bytes, use_putint_shim=use_shim)
            check(host_rc == (exp_ac & 0xFF), f"{name}: host rc {host_rc} == {exp_ac & 0xFF}")

            for opt in ("-O0", "-O1", "-Os"):
                for cpu in ("ext", "basic"):
                    bp = os.path.join(tmp, f"{name}_{opt[1:]}_{cpu}.bin")
                    r_cc = subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", opt, c_path, "-o", bp],
                                          capture_output=True, text=True)
                    check(r_cc.returncode == 0, f"{name} {opt} {cpu} compile: {r_cc.stderr}")
                    if r_cc.returncode != 0:
                        continue
                    cmd = [h10run, "-m", "40000000"] + (["--basic"] if cpu == "basic" else []) + extra_args + [bp]
                    rr = subprocess.run(cmd, input=stdin_bytes, capture_output=True)
                    check(rr.returncode == 0 and rr.stdout == exp_out,
                          f"{name} {opt} {cpu} stdout: rc={rr.returncode} exp={exp_out!r} got={rr.stdout!r}")
                    cmd_r = [h10run, "-r", "-m", "40000000"] + (["--basic"] if cpu == "basic" else []) + extra_args + [bp]
                    rr2 = subprocess.run(cmd_r, input=stdin_bytes, capture_output=True)
                    tail = rr2.stdout[len(exp_out):].decode("utf-8", errors="replace")
                    m = re.search(r"AC=([0-9A-F]{4})", tail)
                    check(bool(m) and int(m.group(1), 16) == (exp_ac & 0xFFFF),
                          f"{name} {opt} {cpu} AC: exp={exp_ac & 0xFFFF:04X} tail={tail!r}")

            for cpu in ("ext", "basic"):
                ap_p = os.path.join(tmp, f"{name}_{cpu}.asm")
                ba_p = os.path.join(tmp, f"{name}_{cpu}_asm.bin")
                r_s = subprocess.run([sgcc, "--target=hitac10", f"--cpu={cpu}", "-Os", "-S", c_path, "-o", ap_p],
                                     capture_output=True, text=True)
                check(r_s.returncode == 0, f"{name} {cpu} -S: {r_s.stderr}")
                if r_s.returncode == 0:
                    asm_txt = open(ap_p, encoding="utf-8").read()
                    if name == "c05_override_fnptr":
                        check("; <dead_code>" not in asm_txt, f"{name} {cpu}: dead_code pruned")
                        check("; <__rt_udiv16>" not in asm_txt, f"{name} {cpu}: no unused __rt_udiv16")
                    r_a = subprocess.run([h10asm, ap_p, "-o", ba_p], capture_output=True, text=True)
                    check(r_a.returncode == 0, f"{name} {cpu} h10asm: {r_a.stderr}")
                    if r_a.returncode == 0:
                        cmd = [h10run, "-m", "40000000"] + (["--basic"] if cpu == "basic" else []) + extra_args + [ba_p]
                        ra = subprocess.run(cmd, input=stdin_bytes, capture_output=True)
                        check(ra.returncode == 0 and ra.stdout == exp_out, f"{name} {cpu} -S/h10asm roundtrip")

        run_elf_and_link_tests(tmp, sgcc, h10run, check)
        run_tinybasic_and_algo_tests(tmp, sgcc, h10run, check, args.examples_dir)

    print(f"test_sgcc_hitac10: {passed} passed, {failed} failed")
    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
