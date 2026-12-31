#!/usr/bin/env python3
"""Comprehensive test suite for sgcc 32-bit Intel 80386 + 80387 backend.
Covers:
  - --target=i386        Linux ELF32 executable (natively executed on Linux x86/x86_64!),
                         ELF32 .o (-c) + multi-file link, flat binary (--fmt=flat), -T script
  - --target=i386-pe     Windows 32-bit PE32 .EXE (CUI & GUI) and .DLL (with .reloc)
  - --target=i386-dos32  DOS32 Linear Executable (LE .EXE for DOS/4GW & DOS/32A)
  - --fpu=387 (default)  Hardware 80387 x87 FPU (arithmetic, NaN, FSQRT/FABS/FSIN/FCOS, printf %f)
  - --fpu=none           Software floating point
  - sgcc --disasm        32-bit FDIS_I386 disassembly of ELF32, ELF .o, PE32, and LE
"""
import argparse
import os
import platform
import shutil
import struct
import subprocess
import sys
import tempfile

PASSED = 0
FAILED = 0


def run_cmd(cmd, cwd=None, timeout=30):
    return subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True, timeout=timeout)


def check(name, cond, detail=""):
    global PASSED, FAILED
    if cond:
        PASSED += 1
        print(f"  [PASS] {name}")
    else:
        FAILED += 1
        print(f"  [FAIL] {name}: {detail}")


def compile_c(sgcc, src, out_path, target="i386", extra=None, cwd=None, filename="t.c"):
    src_path = os.path.join(cwd, filename)
    with open(src_path, "w") as f:
        f.write(src)
    cmd = [sgcc, f"--target={target}", "-o", out_path]
    if extra:
        cmd.extend(extra)
    cmd.append(src_path)
    return run_cmd(cmd, cwd=cwd)


def can_run_i386_native():
    return platform.system() == "Linux" and platform.machine() in ("x86_64", "i386", "i686")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", default="build/sgcc")
    ap.add_argument("--run-pe32", default=None, help="Path to compiled run_pe32 binary")
    args = ap.parse_args()

    sgcc = os.path.abspath(args.sgcc)
    run_pe32 = os.path.abspath(args.run_pe32) if args.run_pe32 else None
    native_elf = can_run_i386_native()

    with tempfile.TemporaryDirectory(prefix="sgcc_i386_") as td:
        # ------------------------------------------------------------------
        # 1. Target registration & predefined macros
        # ------------------------------------------------------------------
        print("=== 1. Targets & Macros ===")
        r = run_cmd([sgcc, "--list-targets"])
        check("list-targets includes i386/pe/dos32",
              r.returncode == 0 and "i386" in r.stdout and "i386-pe" in r.stdout and "i386-dos32" in r.stdout,
              r.stdout + r.stderr)

        macro_src = (
            "int a = __SGCC_I386__;\n"
            "int b = __SGCC_CPU_386__;\n"
            "int f = __SGCC_FPU__;\n"
            "#ifdef __SGCC_FPU_387__\nint f387 = 1;\n#endif\n"
            "#ifdef __SGCC_FPU_NONE__\nint fnone = 1;\n#endif\n"
            "#ifdef _WIN32\nint win32 = 1;\n#endif\n"
            "#ifdef __DOS32__\nint dos32 = 1;\n#endif\n"
        )
        p_mac = os.path.join(td, "mac.c")
        with open(p_mac, "w") as fp:
            fp.write(macro_src)

        r = run_cmd([sgcc, "--target=i386", "-E", p_mac])
        check("i386 default macros (387 enabled)",
              r.returncode == 0 and "int f = 1;" in r.stdout and "int f387 = 1;" in r.stdout,
              r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=i386", "--fpu=none", "-E", p_mac])
        check("i386 --fpu=none macros",
              r.returncode == 0 and "int f = 0;" in r.stdout and "int fnone = 1;" in r.stdout,
              r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=i386-pe", "-E", p_mac])
        check("i386-pe macros (_WIN32 + 387)",
              r.returncode == 0 and "int win32 = 1;" in r.stdout and "int f387 = 1;" in r.stdout,
              r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=i386-dos32", "-E", p_mac])
        check("i386-dos32 macros (__DOS32__ + 387)",
              r.returncode == 0 and "int dos32 = 1;" in r.stdout and "int f387 = 1;" in r.stdout,
              r.stdout + r.stderr)

        # ------------------------------------------------------------------
        # 2. Linux i386 ELF32 executable (compile + header + native run)
        # ------------------------------------------------------------------
        print("=== 2. Linux i386 ELF32 (Core C99 + Runtime) ===")
        core_src = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <setjmp.h>

typedef struct { int x, y, z; } Vec3;
static Vec3 add_vec(Vec3 a, Vec3 b) {
    Vec3 r;
    r.x = a.x + b.x;
    r.y = a.y + b.y;
    r.z = a.z + b.z;
    return r;
}

static int fib(int n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}

static int sum_va(int n, ...) {
    va_list ap;
    va_start(ap, n);
    int s = 0;
    for (int i = 0; i < n; i++) s += va_arg(ap, int);
    va_end(ap);
    return s;
}

static int apply(int (*fn)(int), int v) { return fn(v); }
static int sq(int x) { return x * x; }

static jmp_buf jb;
static int test_jmp(int v) {
    int r = setjmp(jb);
    if (r == 0) longjmp(jb, v);
    return r;
}

int main(int argc, char **argv) {
    // 32-bit signed/unsigned arithmetic & shifts
    int a = -100000, b = 333;
    unsigned int u = 0x80000010u;
    if (a / b != -300 || a % b != -100) return 1;
    if ((u / 16u) != 0x08000001u || (u >> 4) != 0x08000001u) return 2;
    if (((-16) >> 2) != -4) return 3;
    // switch / recursion / fn ptr
    int sw = 0;
    for (int i = 0; i < 4; i++) {
        switch (i) {
        case 0: sw += 1; break;
        case 2: sw += 10; break;
        default: sw += 100; break;
        }
    }
    if (sw != 211) return 4;
    if (fib(10) != 55) return 5;
    if (apply(sq, 12) != 144) return 6;
    // struct by value & return
    Vec3 v1 = {10, 20, 30}, v2 = {1, 2, 3};
    Vec3 v3 = add_vec(v1, v2);
    if (v3.x != 11 || v3.y != 22 || v3.z != 33) return 7;
    // va_arg
    if (sum_va(5, 10, 20, 30, 40, 50) != 150) return 8;
    // setjmp / longjmp
    if (test_jmp(0) != 1) return 9;
    if (test_jmp(42) != 42) return 10;
    // 64-bit long long
    long long ll = 1000000LL * 1000000LL + 7LL;
    if (ll / 1000000LL != 1000000LL || ll % 1000000LL != 7LL) return 11;
    // malloc / calloc / realloc / free (> 100KB to force sys_brk growth!)
    int *p = (int *)calloc(1024, sizeof(int));
    if (!p) return 12;
    for (int i = 0; i < 1024; i++) { if (p[i] != 0) return 13; p[i] = i * 3; }
    p = (int *)realloc(p, 40000 * sizeof(int));
    if (!p) return 14;
    if (p[1023] != 3069) return 15;
    p[39999] = 123456;
    free(p);
    // string & mem ops
    char buf[32];
    strcpy(buf, "hello");
    if (strlen(buf) != 5 || strcmp(buf, "hello") != 0) return 16;
    memmove(buf + 2, buf, 4);
    if (strncmp(buf, "hehell", 6) != 0) return 17;
    // argc / argv
    printf("CORE_OK argc=%d arg1=%s fib=%d\n", argc, argc > 1 ? argv[1] : "none", fib(10));
    return 0;
}
"""
        elf_core = os.path.join(td, "core.elf")
        r = compile_c(sgcc, core_src, elf_core, target="i386", cwd=td, filename="core.c")
        check("compile ELF32 core C99", r.returncode == 0, r.stderr)
        with open(elf_core, "rb") as fp:
            hdr = fp.read(52)
        e_type, e_mach = struct.unpack_from("<HH", hdr, 16)
        check("ELF32 header (ET_EXEC, EM_386)",
              hdr[:4] == b"\x7fELF" and hdr[4] == 1 and e_type == 2 and e_mach == 3,
              f"type={e_type} mach={e_mach}")
        if native_elf:
            rr = run_cmd([elf_core, "world"])
            check("native exec ELF32 core + argc/argv",
                  rr.returncode == 0 and "CORE_OK argc=2 arg1=world fib=55" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # File I/O on Linux ELF32
        fio_src = r"""
#include <stdio.h>
#include <string.h>
int main(void) {
    FILE *f = fopen("i386_test.txt", "w");
    if (!f) return 1;
    fputs("Hello386!", f);
    fclose(f);
    if (rename("i386_test.txt", "i386_test2.txt") != 0) return 2;
    f = fopen("i386_test2.txt", "r");
    if (!f) return 3;
    char b[32];
    size_t n = fread(b, 1, 31, f);
    b[n] = 0;
    fclose(f);
    if (strcmp(b, "Hello386!") != 0) return 4;
    if (remove("i386_test2.txt") != 0) return 5;
    printf("FIO_OK:%s\n", b);
    return 0;
}
"""
        elf_fio = os.path.join(td, "fio.elf")
        r = compile_c(sgcc, fio_src, elf_fio, target="i386", cwd=td, filename="fio.c")
        check("compile ELF32 file I/O", r.returncode == 0, r.stderr)
        if native_elf:
            rr = run_cmd([elf_fio], cwd=td)
            check("native exec ELF32 fopen/fwrite/fread/rename/remove",
                  rr.returncode == 0 and "FIO_OK:Hello386!" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # ------------------------------------------------------------------
        # 3. Hardware 80387 FPU vs Software FPU (--fpu=387 / --fpu=none)
        # ------------------------------------------------------------------
        print("=== 3. 80387 Hardware FPU & Software FPU ===")
        fpu_src = r"""
#include <stdio.h>
#include <math.h>

static double add_d(double a, double b) { return a + b; }
static float mul_f(float a, float b) { return a * b; }

static double poly(double x) {
    // Deep expression to exercise x87 stack spilling + nested calls
    return add_d(x * x * x, add_d(2.0 * x * x, add_d(3.0 * x, 4.0)))
         + ((x + 1.0) * (x + 2.0) + (x + 3.0) * (x + 4.0));
}

int main(void) {
    double a = 3.5, b = 1.25;
    if (a + b != 4.75) return 1;
    if (a - b != 2.25) return 2;
    if (a * b != 4.375) return 3;
    if (a / b != 2.8) return 4;

    // C99 truncation toward zero & unsigned 32-bit conversion (> 2^31)
    if ((int)1.9 != 1 || (int)(-1.9) != -1) return 5;
    unsigned int big = 0x90000000u;
    double dbig = (double)big;
    if ((unsigned int)dbig != 0x90000000u) return 6;

    // NaN semantics (FUCOMPP on 80387)
    double z = 0.0;
    double nanv = z / z;
    if (nanv == nanv) return 7;
    if (!(nanv != nanv)) return 8;
    if (nanv < 1.0 || nanv <= 1.0 || nanv > 1.0 || nanv >= 1.0) return 9;
    if (!nanv) return 10; // NaN is truthy

    // float precision & calls
    float fv = mul_f(1.5f, 2.5f);
    if (fv != 3.75f) return 11;

    // Deep nested FP + calls
    double pv = poly(2.0); // (8+8+6+4) + (3*4 + 5*6) = 26 + 42 = 68
    if (pv != 68.0) return 12;

    // 80387 hardware math intrinsics: sqrt, fabs, sin, cos
    double sq = sqrt(2.0);
    double fb = fabs(-9.25);
    double sn = sin(0.5);
    double cs = cos(0.5);
    double id = sn * sn + cs * cs;
    if (fb != 9.25) return 13;
    if (sq < 1.4142 || sq > 1.4143) return 14;
    if (id < 0.999999 || id > 1.000001) return 15;

    printf("FPU_OK sq=%.4f id=%.4f pv=%.1f\n", sq, id, pv);
    return 0;
}
"""
        elf_387 = os.path.join(td, "fpu387.elf")
        r = compile_c(sgcc, fpu_src, elf_387, target="i386", extra=["--fpu=387"], cwd=td, filename="fpu.c")
        check("compile ELF32 --fpu=387", r.returncode == 0, r.stderr)
        # Disassemble and verify real 80387 opcodes
        rd = run_cmd([sgcc, "--disasm", elf_387])
        check("disasm ELF32 contains 80387 opcodes (fninit/fucompp/fsqrt/fsin/fcos)",
              rd.returncode == 0 and "fninit" in rd.stdout and "fucompp" in rd.stdout
              and "fsqrt" in rd.stdout and "fsin" in rd.stdout and "fcos" in rd.stdout,
              rd.stderr or rd.stdout[:400])
        if native_elf:
            rr = run_cmd([elf_387])
            check("native exec ELF32 --fpu=387",
                  rr.returncode == 0 and "FPU_OK sq=1.4142 id=1.0000 pv=68.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        elf_soft = os.path.join(td, "fpusoft.elf")
        r = compile_c(sgcc, fpu_src, elf_soft, target="i386", extra=["--fpu=none"], cwd=td, filename="fpu.c")
        check("compile ELF32 --fpu=none (soft-float)", r.returncode == 0, r.stderr)
        if native_elf:
            rr = run_cmd([elf_soft])
            check("native exec ELF32 --fpu=none",
                  rr.returncode == 0 and "FPU_OK sq=1.4142 id=1.0000 pv=68.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # ------------------------------------------------------------------
        # 4. Multi-file -c ELF32 .o link, -Map, --disasm-out, --fmt=flat, -T
        # ------------------------------------------------------------------
        print("=== 4. Multi-file ELF32 .o Link, Flat Binary, & Linker Script ===")
        m1_src = (
            "extern int helper(int x);\n"
            "extern double fmul2(double v);\n"
            "#include <stdio.h>\n"
            "int main(void) {\n"
            "    int h = helper(21);\n"
            "    double d = fmul2(3.25);\n"
            "    printf(\"LINK_OK h=%d d=%.2f\\n\", h, d);\n"
            "    return (h == 42 && d == 6.5) ? 0 : 1;\n"
            "}\n"
        )
        m2_src = (
            "int g_bias = 0;\n"
            "int helper(int x) { return x * 2 + g_bias; }\n"
            "double fmul2(double v) { return v * 2.0; }\n"
        )
        o1 = os.path.join(td, "m1.o")
        o2 = os.path.join(td, "m2.o")
        r1 = compile_c(sgcc, m1_src, o1, target="i386", extra=["-c"], cwd=td, filename="m1.c")
        r2 = compile_c(sgcc, m2_src, o2, target="i386", extra=["-c"], cwd=td, filename="m2.c")
        check("compile ELF32 -c m1.o & m2.o", r1.returncode == 0 and r2.returncode == 0,
              r1.stderr + r2.stderr)

        rd_o = run_cmd([sgcc, "--disasm", o1])
        check("disasm ELF32 .o (i386 + R_386_PC32)",
              rd_o.returncode == 0 and "i386 object disassembly" in rd_o.stdout and "R_386_PC32" in rd_o.stdout,
              rd_o.stderr or rd_o.stdout[:300])

        linked = os.path.join(td, "linked.elf")
        lmap = os.path.join(td, "linked.map")
        ldis = os.path.join(td, "linked.dis")
        rl = run_cmd([sgcc, "-o", linked, "-Map", lmap, "--disasm-out", ldis, o1, o2])
        check("link m1.o + m2.o -> ELF32 (+Map +disasm)", rl.returncode == 0 and os.path.exists(lmap) and os.path.exists(ldis),
              rl.stderr)
        if native_elf:
            rr = run_cmd([linked])
            check("native exec linked multi-file ELF32",
                  rr.returncode == 0 and "LINK_OK h=42 d=6.50" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        flat_bin = os.path.join(td, "flat.bin")
        rf = compile_c(sgcc, "int main(void) { __asm__(\"nop\"); return 7; }\n",
                       flat_bin, target="i386", extra=["--fmt=flat"], cwd=td, filename="flat.c")
        check("compile --target=i386 --fmt=flat",
              rf.returncode == 0 and os.path.getsize(flat_bin) > 10, rf.stderr)

        ld_script = os.path.join(td, "i386.ld")
        with open(ld_script, "w") as fp:
            fp.write("SECTIONS {\n  . = 0x00100000;\n  .text : { *(.text*) }\n  .rodata : { *(.rodata*) }\n  .data : { *(.data*) }\n  .bss : { *(.bss*) }\n}\n")
        ld_out = os.path.join(td, "ld_flat.bin")
        rld = compile_c(sgcc, "int g = 99; int main(void) { return g; }\n",
                        ld_out, target="i386", extra=["-T", ld_script], cwd=td, filename="ldtest.c")
        check("compile --target=i386 -T linker script",
              rld.returncode == 0 and os.path.getsize(ld_out) > 10, rld.stderr)

        # ------------------------------------------------------------------
        # 5. Windows 32-bit PE32 (.EXE CUI, .EXE GUI, .DLL)
        # ------------------------------------------------------------------
        print("=== 5. Windows 32-bit PE32 (.EXE / .DLL) ===")
        pe_cui_src = r"""
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

int main(void) {
    DWORD ver = GetVersion();
    DWORD tick = GetTickCount();
    int *arr = (int *)calloc(64, sizeof(int));
    if (!arr) return 1;
    arr[63] = 777;
    arr = (int *)realloc(arr, 128 * sizeof(int));
    if (!arr || arr[63] != 777) return 2;
    free(arr);
    double s = sin(0.5), c = cos(0.5);
    double id = s * s + c * c;
    printf("PE32_CUI ver=0x%x tick=%u id=%.4f sq=%.4f\n",
           (unsigned)ver, (unsigned)tick, id, sqrt(9.0));
    return 42;
}
"""
        pe_cui = os.path.join(td, "cui.exe")
        r = compile_c(sgcc, pe_cui_src, pe_cui, target="i386-pe", cwd=td, filename="cui.c")
        check("compile PE32 CUI .EXE (80387)", r.returncode == 0, r.stderr)
        with open(pe_cui, "rb") as fp:
            pb = fp.read()
        lfanew = struct.unpack_from("<I", pb, 60)[0]
        pmach = struct.unpack_from("<H", pb, lfanew + 4)[0]
        pmagic = struct.unpack_from("<H", pb, lfanew + 24)[0]
        psubsys = struct.unpack_from("<H", pb, lfanew + 24 + 68)[0]
        check("PE32 header valid (PE\\0\\0, I386, PE32, CUI=3)",
              pb[:2] == b"MZ" and pb[lfanew:lfanew + 4] == b"PE\0\0" and pmach == 0x014C and pmagic == 0x010B and psubsys == 3,
              f"mach={pmach:#x} magic={pmagic:#x} subsys={psubsys}")
        rd_pe = run_cmd([sgcc, "--disasm", pe_cui])
        check("disasm PE32 .EXE", rd_pe.returncode == 0 and "Win32 PE32 .EXE" in rd_pe.stdout, rd_pe.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, pe_cui])
            check("run PE32 CUI .EXE (preferred base)",
                  rr.returncode == 42 and "PE32_CUI ver=0xa280105 tick=123456 id=1.0000 sq=3.0000" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")
            rr2 = run_cmd([run_pe32, "--reloc", pe_cui])
            check("run PE32 CUI .EXE (--reloc base relocated)",
                  rr2.returncode == 42 and "PE32_CUI ver=0xa280105 tick=123456 id=1.0000 sq=3.0000" in rr2.stdout,
                  f"rc={rr2.returncode} out={rr2.stdout!r} err={rr2.stderr!r}")

        # PE32 CUI soft-float + file I/O
        pe_soft_src = r"""
#include <stdio.h>
#include <string.h>
int main(void) {
    FILE *f = fopen("pe_fio.txt", "w");
    if (!f) return 1;
    fputs("Win32FileOK", f);
    fclose(f);
    f = fopen("pe_fio.txt", "r");
    if (!f) return 2;
    char b[32];
    size_t n = fread(b, 1, 31, f);
    b[n] = 0;
    fclose(f);
    remove("pe_fio.txt");
    double x = 1.5 * 3.0;
    printf("PE_SOFT %s %.2f\n", b, x);
    return strcmp(b, "Win32FileOK") == 0 ? 0 : 3;
}
"""
        pe_soft = os.path.join(td, "cui_soft.exe")
        r = compile_c(sgcc, pe_soft_src, pe_soft, target="i386-pe", extra=["--fpu=none"], cwd=td, filename="cui_soft.c")
        check("compile PE32 --fpu=none + file I/O", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, pe_soft], cwd=td)
            check("run PE32 --fpu=none + CreateFileA/ReadFile/WriteFile",
                  rr.returncode == 0 and "PE_SOFT Win32FileOK 4.50" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # PE32 GUI .EXE (WinMain + CALLBACK WndProc + USER32/GDI32)
        pe_gui_src = r"""
#include <windows.h>

static int g_painted = 0;

LRESULT CALLBACK WndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hw, &ps);
        TextOutA(hdc, 10, 20, "Hello Win32!", 12);
        EndPaint(hw, &ps);
        g_painted = 1;
        return 0;
    }
    if (msg == WM_DESTROY) {
        PostQuitMessage(g_painted ? 77 : 99);
        return 0;
    }
    return DefWindowProcA(hw, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASSA wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconA(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "SgccWin32";
    if (!RegisterClassA(&wc)) return 1;
    HWND hw = CreateWindowExA(0, "SgccWin32", "SGCC GUI", WS_OVERLAPPEDWINDOW,
                              CW_USEDEFAULT, CW_USEDEFAULT, 320, 240,
                              NULL, NULL, hInst, NULL);
    ShowWindow(hw, nShow);
    UpdateWindow(hw);
    MessageBoxA(hw, "Running!", "SGCC", MB_OK);
    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return (int)msg.wParam;
}
"""
        pe_gui = os.path.join(td, "gui.exe")
        r = compile_c(sgcc, pe_gui_src, pe_gui, target="i386-pe", cwd=td, filename="gui.c")
        check("compile PE32 GUI .EXE (WinMain + WndProc)", r.returncode == 0, r.stderr)
        with open(pe_gui, "rb") as fp:
            gb = fp.read()
        glfa = struct.unpack_from("<I", gb, 60)[0]
        gsub = struct.unpack_from("<H", gb, glfa + 24 + 68)[0]
        check("PE32 GUI Subsystem == 2", gsub == 2, f"subsys={gsub}")
        if run_pe32:
            rr = run_cmd([run_pe32, "--trace", "--reloc", pe_gui])
            check("run PE32 GUI .EXE (WndProc stdcall callback + GDI32 + --reloc)",
                  rr.returncode == 77 and 'TextOutA(10,20,"Hello Win32!")' in rr.stdout
                  and 'MessageBoxA("SGCC", "Running!", 0x0)' in rr.stdout
                  and "PostQuitMessage(77)" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # PE32 .DLL (DllMain + dllexport stdcall + base relocation)
        pe_dll_src = r"""
#include <windows.h>
#include <math.h>

static int g_init_val = 0;

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID res) {
    if (reason == DLL_PROCESS_ATTACH) g_init_val = 100;
    return TRUE;
}

int EXPORT WINAPI AddMul(int a, int b, int c) {
    return g_init_val + a * b + c;
}

int EXPORT WINAPI HypotInt(int a, int b) {
    double h = sqrt((double)(a * a + b * b));
    return (int)(h + 0.5);
}
"""
        pe_dll = os.path.join(td, "calc.dll")
        r = compile_c(sgcc, pe_dll_src, pe_dll, target="i386-pe", cwd=td, filename="calc_dll.c")
        check("compile PE32 .DLL", r.returncode == 0, r.stderr)
        with open(pe_dll, "rb") as fp:
            db = fp.read()
        dlfa = struct.unpack_from("<I", db, 60)[0]
        dchars = struct.unpack_from("<H", db, dlfa + 22)[0]
        check("PE32 DLL Characteristics (0x2000)", (dchars & 0x2000) != 0, f"chars={dchars:#x}")
        rd_dll = run_cmd([sgcc, "--disasm", pe_dll])
        check("disasm PE32 .DLL", rd_dll.returncode == 0 and "Win32 PE32 .DLL" in rd_dll.stdout, rd_dll.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, "--call", "AddMul", pe_dll, "6", "7", "3"])
            check("run PE32 .DLL AddMul(6,7,3) == 145",
                  rr.returncode == 0 and "RET=145" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")
            rr2 = run_cmd([run_pe32, "--reloc", "--call", "HypotInt", pe_dll, "3", "4"])
            check("run PE32 .DLL --reloc HypotInt(3,4) == 5 (80387 sqrt)",
                  rr2.returncode == 0 and "RET=5" in rr2.stdout,
                  f"rc={rr2.returncode} out={rr2.stdout!r} err={rr2.stderr!r}")

        # ------------------------------------------------------------------
        # 6. DOS32 Linear Executable (LE .EXE for DOS/4GW & DOS/32A)
        # ------------------------------------------------------------------
        print("=== 6. DOS32 Linear Executable (LE .EXE) ===")
        dos32_src = r"""
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

static int g_val = 1234;
static int g_bss;

int main(void) {
    g_bss = 56;
    int *p = (int *)calloc(32, sizeof(int));
    if (!p) return 1;
    p[31] = g_val + g_bss;
    int v = p[31];
    free(p);
    double s = sqrt(25.0) + sin(0.0) + cos(0.0);
    printf("DOS32_OK v=%d f=%.2f\n", v, s);
    return 19;
}
"""
        le_exe = os.path.join(td, "dos32.exe")
        r = compile_c(sgcc, dos32_src, le_exe, target="i386-dos32", cwd=td, filename="dos32.c")
        check("compile DOS32 LE .EXE (80387)", r.returncode == 0, r.stderr)
        with open(le_exe, "rb") as fp:
            lb = fp.read()
        llfa = struct.unpack_from("<I", lb, 60)[0]
        lcpu, los = struct.unpack_from("<HH", lb, llfa + 8)
        check("DOS32 LE header valid (MZ + LE + CPU=386)",
              lb[:2] == b"MZ" and lb[llfa:llfa + 2] == b"LE" and lcpu == 2 and los == 1,
              f"sig={lb[llfa:llfa+2]!r} cpu={lcpu} os={los}")
        rd_le = run_cmd([sgcc, "--disasm", le_exe])
        check("disasm DOS32 LE .EXE", rd_le.returncode == 0 and "DOS32 LE .EXE" in rd_le.stdout, rd_le.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, le_exe])
            check("run DOS32 LE .EXE (INT 21h + LE fixups + heap + 80387)",
                  rr.returncode == 19 and "DOS32_OK v=1290 f=6.00" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        dos32_soft_src = r"""
#include <stdio.h>
#include <string.h>
int main(void) {
    FILE *f = fopen("d32_fio.txt", "w");
    if (!f) return 1;
    fputs("DOS4GW!", f);
    fclose(f);
    f = fopen("d32_fio.txt", "r");
    if (!f) return 2;
    char b[16];
    size_t n = fread(b, 1, 15, f);
    b[n] = 0;
    fclose(f);
    remove("d32_fio.txt");
    printf("DOS32_SOFT %s %.2f\n", b, 2.25 * 4.0);
    return strcmp(b, "DOS4GW!") == 0 ? 0 : 3;
}
"""
        le_soft = os.path.join(td, "dos32_soft.exe")
        r = compile_c(sgcc, dos32_soft_src, le_soft, target="i386-dos32", extra=["--fpu=none"], cwd=td, filename="dos32_soft.c")
        check("compile DOS32 LE --fpu=none + file I/O", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, le_soft], cwd=td)
            check("run DOS32 LE --fpu=none + INT 21h file I/O",
                  rr.returncode == 0 and "DOS32_SOFT DOS4GW! 9.00" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # ------------------------------------------------------------------
        # 7. Intel 80486 + Integrated 486 FPU (ELF32, PE32, DOS32 LE, 486SX)
        # ------------------------------------------------------------------
        print("=== 7. Intel 80486 + 486 FPU (i486 / i486-pe / i486-dos32 / 486sx) ===")
        r = run_cmd([sgcc, "--list-targets"])
        check("list-targets includes i486/i486-pe/i486-dos32",
              r.returncode == 0 and "i486" in r.stdout and "i486-pe" in r.stdout and "i486-dos32" in r.stdout,
              r.stdout + r.stderr)

        m486_src = (
            "#ifdef __SGCC_CPU_486__\nint c486 = 1;\n#endif\n"
            "#ifdef __i486__\nint gi486 = 1;\n#endif\n"
            "int fpu = __SGCC_FPU__;\n"
            "#ifdef __SGCC_FPU_486__\nint f486 = 1;\n#endif\n"
            "#ifdef __SGCC_FPU_NONE__\nint fnone = 1;\n#endif\n"
        )
        p_m486 = os.path.join(td, "m486.c")
        with open(p_m486, "w") as fp:
            fp.write(m486_src)
        r = run_cmd([sgcc, "--target=i486", "-E", p_m486])
        check("i486 macros (__SGCC_CPU_486__ + __i486__ + __SGCC_FPU_486__)",
              r.returncode == 0 and "int c486 = 1;" in r.stdout and "int gi486 = 1;" in r.stdout
              and "int fpu = 1;" in r.stdout and "int f486 = 1;" in r.stdout, r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=i386", "--cpu=486sx", "-E", p_m486])
        check("486sx macros (486 CPU, FPU off by default)",
              r.returncode == 0 and "int c486 = 1;" in r.stdout and "int fpu = 0;" in r.stdout
              and "int fnone = 1;" in r.stdout, r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=i386", "--cpu=486sx", "--fpu=487", "-E", p_m486])
        check("486sx --fpu=487 macros (FPU enabled)",
              r.returncode == 0 and "int c486 = 1;" in r.stdout and "int fpu = 1;" in r.stdout
              and "int f486 = 1;" in r.stdout, r.stdout + r.stderr)

        i486_src = r"""
#include <stdio.h>
#include <math.h>

static int g_cnt = 10;
static int g_cas = 100;

int main(void) {
    unsigned int b32 = __builtin_bswap32(0x12345678u);
    if (b32 != 0x78563412u) return 1;
    unsigned int b16 = __builtin_bswap16(0xABCDu);
    if (b16 != 0xCDABu) return 2;

    int old = __sync_fetch_and_add(&g_cnt, 7);
    if (old != 10 || g_cnt != 17) return 3;

    int prev_fail = __sync_val_compare_and_swap(&g_cas, 55, 200);
    if (prev_fail != 100 || g_cas != 100) return 4;
    int prev_ok = __sync_val_compare_and_swap(&g_cas, 100, 200);
    if (prev_ok != 100 || g_cas != 200) return 5;
    int bok = __sync_bool_compare_and_swap(&g_cas, 200, 300);
    int bng = __sync_bool_compare_and_swap(&g_cas, 200, 400);
    if (bok != 1 || bng != 0 || g_cas != 300) return 6;

    // 486 integrated FPU
    double v = sqrt(16.0) + fabs(-2.5) + sin(0.0) + cos(0.0); // 4 + 2.5 + 0 + 1 = 7.5
    double z = 0.0, nanv = z / z;
    if (nanv == nanv || !(nanv != nanv)) return 7;
    if (v != 7.5) return 8;

    printf("I486_OK b32=0x%x cnt=%d cas=%d v=%.2f\n", b32, g_cnt, g_cas, v);
    return 0;
}
"""
        elf_486 = os.path.join(td, "t486.elf")
        r = compile_c(sgcc, i486_src, elf_486, target="i486", cwd=td, filename="t486.c")
        check("compile ELF32 --target=i486 (486 + FPU)", r.returncode == 0, r.stderr)
        rd486 = run_cmd([sgcc, "--disasm", elf_486])
        check("disasm i486 emits bswap/lock xadd/lock cmpxchg/fninit/fsqrt/fsin/fcos",
              rd486.returncode == 0 and "bswap eax" in rd486.stdout
              and "lock xadd" in rd486.stdout and "lock cmpxchg" in rd486.stdout
              and "fninit" in rd486.stdout and "fsqrt" in rd486.stdout
              and "fsin" in rd486.stdout and "fcos" in rd486.stdout,
              rd486.stderr or rd486.stdout[:500])
        if native_elf:
            rr = run_cmd([elf_486])
            check("native exec ELF32 --target=i486",
                  rr.returncode == 0 and "I486_OK b32=0x78563412 cnt=17 cas=300 v=7.50" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # Verify 80386 fallback on exact same source (no bswap/xadd/cmpxchg)
        elf_386fb = os.path.join(td, "t386fb.elf")
        r = compile_c(sgcc, i486_src, elf_386fb, target="i386", cwd=td, filename="t486.c")
        check("compile ELF32 --target=i386 fallback for bswap/atomics", r.returncode == 0, r.stderr)
        rd386fb = run_cmd([sgcc, "--disasm", elf_386fb])
        check("disasm i386 avoids 486-only bswap/xadd/cmpxchg",
              rd386fb.returncode == 0 and "bswap" not in rd386fb.stdout
              and "xadd" not in rd386fb.stdout and "cmpxchg" not in rd386fb.stdout,
              rd386fb.stderr)
        if native_elf:
            rr = run_cmd([elf_386fb])
            check("native exec ELF32 --target=i386 fallback",
                  rr.returncode == 0 and "I486_OK b32=0x78563412 cnt=17 cas=300 v=7.50" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # 486SX (486 integer opcodes + soft-float)
        elf_486sx = os.path.join(td, "t486sx.elf")
        r = compile_c(sgcc, i486_src, elf_486sx, target="i386", extra=["--cpu=486sx"], cwd=td, filename="t486.c")
        check("compile ELF32 --cpu=486sx (486 + soft-float)", r.returncode == 0, r.stderr)
        rd486sx = run_cmd([sgcc, "--disasm", elf_486sx])
        check("disasm 486sx has bswap/xadd/cmpxchg and no fninit",
              rd486sx.returncode == 0 and "bswap eax" in rd486sx.stdout and "fninit" not in rd486sx.stdout,
              rd486sx.stderr)
        if native_elf:
            rr = run_cmd([elf_486sx])
            check("native exec ELF32 --cpu=486sx",
                  rr.returncode == 0 and "I486_OK b32=0x78563412 cnt=17 cas=300 v=7.50" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # Multi-file -c link with --target=i486
        o486_1 = os.path.join(td, "a486.o")
        o486_2 = os.path.join(td, "b486.o")
        r1 = compile_c(sgcc, "extern unsigned int rev32(unsigned int x);\n#include <stdio.h>\nint main(void){ unsigned int v = rev32(0x11223344u); printf(\"L486=%x\\n\", v); return v == 0x44332211u ? 0 : 1; }\n",
                       o486_1, target="i486", extra=["-c"], cwd=td, filename="a486.c")
        r2 = compile_c(sgcc, "unsigned int rev32(unsigned int x) { return __builtin_bswap32(x); }\n",
                       o486_2, target="i486", extra=["-c"], cwd=td, filename="b486.c")
        lnk486 = os.path.join(td, "lnk486.elf")
        rl = run_cmd([sgcc, "-o", lnk486, o486_1, o486_2])
        check("compile & link multi-file i486 ELF32 .o", r1.returncode == 0 and r2.returncode == 0 and rl.returncode == 0,
              r1.stderr + r2.stderr + rl.stderr)
        if native_elf:
            rr = run_cmd([lnk486])
            check("native exec linked i486 ELF32", rr.returncode == 0 and "L486=44332211" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # Win32 PE32 --target=i486-pe
        pe_486 = os.path.join(td, "t486_pe.exe")
        r = compile_c(sgcc, i486_src, pe_486, target="i486-pe", cwd=td, filename="t486.c")
        check("compile Win32 PE32 --target=i486-pe", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, "--reloc", pe_486])
            check("run Win32 PE32 --target=i486-pe (--reloc + 486 FPU)",
                  rr.returncode == 0 and "I486_OK b32=0x78563412 cnt=17 cas=300 v=7.50" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # DOS32 LE --target=i486-dos32 (cpu_type == 3!)
        le_486 = os.path.join(td, "t486_le.exe")
        r = compile_c(sgcc, i486_src, le_486, target="i486-dos32", cwd=td, filename="t486.c")
        check("compile DOS32 LE --target=i486-dos32", r.returncode == 0, r.stderr)
        with open(le_486, "rb") as fp:
            l4b = fp.read()
        l4off = struct.unpack_from("<I", l4b, 60)[0]
        l4cpu = struct.unpack_from("<H", l4b, l4off + 8)[0]
        check("DOS32 LE header cpu_type == 3 (80486)", l4cpu == 3, f"cpu={l4cpu}")
        rd_l4 = run_cmd([sgcc, "--disasm", le_486])
        check("disasm DOS32 LE i486 shows CPU=80486(3) and bswap",
              rd_l4.returncode == 0 and "CPU=80486(3)" in rd_l4.stdout and "bswap eax" in rd_l4.stdout,
              rd_l4.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, le_486])
            check("run DOS32 LE --target=i486-dos32 (80486 + 486 FPU)",
                  rr.returncode == 0 and "I486_OK b32=0x78563412 cnt=17 cas=300 v=7.50" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # ------------------------------------------------------------------
        # 8. Intel Pentium (P5 / i586) & Pentium MMX (P55C / pentium-mmx)
        # ------------------------------------------------------------------
        print("=== 8. Intel Pentium (i586) & Pentium MMX (pentium-mmx) ===")
        r = run_cmd([sgcc, "--list-targets"])
        check("list-targets includes i586* & pentium-mmx*",
              r.returncode == 0 and "i586" in r.stdout and "i586-pe" in r.stdout
              and "i586-dos32" in r.stdout and "pentium-mmx" in r.stdout
              and "pentium-mmx-pe" in r.stdout and "pentium-mmx-dos32" in r.stdout,
              r.stdout + r.stderr)

        m586_src = (
            "#ifdef __SGCC_CPU_586__\nint c586 = 1;\n#endif\n"
            "#ifdef __pentium__\nint gpent = 1;\n#endif\n"
            "#ifdef __SGCC_FPU_586__\nint f586 = 1;\n#endif\n"
            "#ifdef __MMX__\nint gmmx = 1;\n#endif\n"
            "#ifdef __pentium_mmx__\nint gpmmx = 1;\n#endif\n"
        )
        p_m586 = os.path.join(td, "m586.c")
        with open(p_m586, "w") as fp:
            fp.write(m586_src)
        r = run_cmd([sgcc, "--target=i586", "-E", p_m586])
        check("i586 macros (__SGCC_CPU_586__ + __pentium__ + __SGCC_FPU_586__, no __MMX__)",
              r.returncode == 0 and "int c586 = 1;" in r.stdout and "int gpent = 1;" in r.stdout
              and "int f586 = 1;" in r.stdout and "int gmmx = 1;" not in r.stdout,
              r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=pentium-mmx", "-E", p_m586])
        check("pentium-mmx macros (+ __MMX__ + __pentium_mmx__)",
              r.returncode == 0 and "int c586 = 1;" in r.stdout and "int gmmx = 1;" in r.stdout
              and "int gpmmx = 1;" in r.stdout, r.stdout + r.stderr)

        p5_src = r"""
#include <stdio.h>
#include <math.h>
#include <cpuid.h>

static long long g_val64 = 0x1122334455667788LL;

int main(void) {
    unsigned long long t1 = __rdtsc();
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    __get_cpuid(0, &eax, &ebx, &ecx, &edx);
    if (eax == 0 || ebx == 0) return 1;

    // 64-bit atomic CMPXCHG8B (Pentium P5)
    long long wrong = 0x1111111111111111LL;
    long long exp   = 0x1122334455667788LL;
    long long next  = 0x0102030405060708LL;
    if (__sync_bool_compare_and_swap(&g_val64, wrong, next) != 0) return 2;
    if (__sync_bool_compare_and_swap(&g_val64, exp, next) != 1) return 3;
    if (g_val64 != next) return 4;
    long long prev = __sync_val_compare_and_swap(&g_val64, next, exp);
    if (prev != next || g_val64 != exp) return 5;

    unsigned long long t2 = __rdtsc();
    if (t2 < t1 || t2 == 0ULL) return 6;
    double sq = sqrt(49.0);
    if (sq != 7.0) return 7;
    printf("P5_OK leaf0=%u sq=%.1f\n", eax, sq);
    return 0;
}
"""
        elf_p5 = os.path.join(td, "p5.elf")
        r = compile_c(sgcc, p5_src, elf_p5, target="i586", cwd=td, filename="p5.c")
        check("compile ELF32 --target=i586 (Pentium P5)", r.returncode == 0, r.stderr)
        rdp5 = run_cmd([sgcc, "--disasm", elf_p5])
        check("disasm i586 emits rdtsc/cpuid/lock cmpxchg8b/fsqrt",
              rdp5.returncode == 0 and "rdtsc" in rdp5.stdout and "cpuid" in rdp5.stdout
              and "lock cmpxchg8b" in rdp5.stdout and "fsqrt" in rdp5.stdout,
              rdp5.stderr or rdp5.stdout[:500])
        if native_elf:
            rr = run_cmd([elf_p5])
            check("native exec ELF32 --target=i586 (RDTSC + CPUID + CMPXCHG8B + FPU)",
                  rr.returncode == 0 and "P5_OK leaf0=" in rr.stdout and "sq=7.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        mmx_src = r"""
#include <stdio.h>
#include <math.h>
#include <mmintrin.h>

int main(void) {
    // 1. Packed 16-bit add/sub & nested expressions
    __m64 a16 = _mm_set_pi16(100, 200, 300, 400);
    __m64 b16 = _mm_set_pi16(10, 20, 30, 40);
    __m64 s16 = _mm_add_pi16(a16, b16);
    short r16[4];
    *(__m64 *)r16 = s16;
    if (r16[0] != 440 || r16[1] != 330 || r16[2] != 220 || r16[3] != 110) return 1;

    // 2. Unsigned 8-bit saturating add & sub (PADDUSB / PSUBUSB)
    __m64 u1 = _mm_set_pi8((char)200, (char)100, 50, 10, 0, 0, 0, 0);
    __m64 u2 = _mm_set_pi8((char)100, (char)50,  80, 20, 0, 0, 0, 0);
    unsigned char us[8], ud[8];
    *(__m64 *)us = _mm_adds_pu8(u1, u2);
    *(__m64 *)ud = _mm_subs_pu8(u1, u2);
    if (us[7] != 255 || us[6] != 150 || us[5] != 130 || us[4] != 30) return 2;
    if (ud[7] != 100 || ud[6] != 50  || ud[5] != 0   || ud[4] != 0)  return 3;

    // 3. Signed 16-bit saturating add (PADDSW)
    __m64 sa = _mm_set_pi16(30000, -30000, 100, -100);
    __m64 sb = _mm_set_pi16(10000, -10000, 50, 50);
    *(__m64 *)r16 = _mm_adds_pi16(sa, sb);
    if (r16[3] != 32767 || r16[2] != -32768 || r16[1] != 150 || r16[0] != -50) return 4;

    // 4. Multiply-add (PMADDWD): [2,3,4,5] . [10,20,30,40] -> [2*10+3*20=80, 4*30+5*40=320]
    __m64 m1 = _mm_set_pi16(5, 4, 3, 2);
    __m64 m2 = _mm_set_pi16(40, 30, 20, 10);
    int r32[2];
    *(__m64 *)r32 = _mm_madd_pi16(m1, m2);
    if (r32[0] != 80 || r32[1] != 320) return 5;

    // 5. Pack signed 16-bit -> unsigned saturated 8-bit (PACKUSWB)
    __m64 p1 = _mm_set_pi16(300, -5, 42, 0);
    __m64 p2 = _mm_set_pi16(255, 128, -100, 1);
    unsigned char pk[8];
    *(__m64 *)pk = _mm_packs_pu16(p1, p2);
    if (pk[0] != 0 || pk[1] != 42 || pk[2] != 0 || pk[3] != 255) return 6;
    if (pk[4] != 1 || pk[5] != 0  || pk[6] != 128 || pk[7] != 255) return 7;

    // 6. Bitwise, comparison, shift, and MOVD conversions
    __m64 sh = _mm_slli_pi16(_mm_set_pi16(1, 2, 3, 4), 3);
    *(__m64 *)r16 = sh;
    if (r16[0] != 32 || r16[1] != 24 || r16[2] != 16 || r16[3] != 8) return 8;
    __m64 eq = _mm_cmpeq_pi16(_mm_set_pi16(5, 6, 7, 8), _mm_set_pi16(5, 0, 7, 0));
    *(__m64 *)r16 = eq;
    if (r16[3] != -1 || r16[2] != 0 || r16[1] != -1 || r16[0] != 0) return 9;
    __m64 md = _mm_cvtsi32_si64(0x13572468);
    if (_mm_cvtsi64_si32(md) != 0x13572468) return 10;

    // 7. EMMS restores x87 FPU state so Pentium FPU works right after MMX!
    _mm_empty();
    double fv = sqrt(25.0) + sin(0.0) + cos(0.0); // 5 + 0 + 1 = 6.0
    if (fv != 6.0) return 11;

    printf("MMX_OK madd=%d,%d fv=%.2f\n", r32[0], r32[1], fv);
    return 0;
}
"""
        elf_mmx = os.path.join(td, "mmx.elf")
        r = compile_c(sgcc, mmx_src, elf_mmx, target="pentium-mmx", cwd=td, filename="mmx.c")
        check("compile ELF32 --target=pentium-mmx", r.returncode == 0, r.stderr)
        rdmmx = run_cmd([sgcc, "--disasm", elf_mmx])
        check("disasm pentium-mmx emits movq/movd/paddw/paddusb/pmaddwd/packuswb/psllw/emms",
              rdmmx.returncode == 0 and "movq mm0" in rdmmx.stdout and "movd" in rdmmx.stdout
              and "paddw mm0" in rdmmx.stdout and "paddusb mm0" in rdmmx.stdout
              and "pmaddwd mm0" in rdmmx.stdout and "packuswb mm0" in rdmmx.stdout
              and "psllw mm0, mm1" in rdmmx.stdout and "emms" in rdmmx.stdout,
              rdmmx.stderr or rdmmx.stdout[:500])
        if native_elf:
            rr = run_cmd([elf_mmx])
            check("native exec ELF32 --target=pentium-mmx (MMX SIMD + EMMS + FPU)",
                  rr.returncode == 0 and "MMX_OK madd=80,320 fv=6.00" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # Verify <mmintrin.h> is rejected without MMX
        r_nommx = compile_c(sgcc, mmx_src, os.path.join(td, "nommx.elf"),
                            target="i586", cwd=td, filename="mmx.c")
        check("<mmintrin.h> rejected on plain i586 (no MMX)", r_nommx.returncode != 0,
              "expected error without MMX")

        # Multi-file -c link with --target=pentium-mmx
        om1 = os.path.join(td, "mmx1.o")
        om2 = os.path.join(td, "mmx2.o")
        r1 = compile_c(sgcc, "extern int mmx_dot(short a0, short a1, short b0, short b1);\n#include <stdio.h>\nint main(void){ int r = mmx_dot(3, 4, 10, 20); printf(\"LMMX=%d\\n\", r); return r == 110 ? 0 : 1; }\n",
                       om1, target="pentium-mmx", extra=["-c"], cwd=td, filename="mmx1.c")
        r2 = compile_c(sgcc, "#include <mmintrin.h>\nint mmx_dot(short a0, short a1, short b0, short b1){ __m64 r = _mm_madd_pi16(_mm_set_pi16(0,0,a1,a0), _mm_set_pi16(0,0,b1,b0)); int v = _mm_cvtsi64_si32(r); _mm_empty(); return v; }\n",
                       om2, target="pentium-mmx", extra=["-c"], cwd=td, filename="mmx2.c")
        lnk_mmx = os.path.join(td, "lnk_mmx.elf")
        rl = run_cmd([sgcc, "-o", lnk_mmx, om1, om2])
        check("compile & link multi-file pentium-mmx ELF32 .o",
              r1.returncode == 0 and r2.returncode == 0 and rl.returncode == 0,
              r1.stderr + r2.stderr + rl.stderr)
        if native_elf:
            rr = run_cmd([lnk_mmx])
            check("native exec linked pentium-mmx ELF32",
                  rr.returncode == 0 and "LMMX=110" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # Win32 PE32 --target=pentium-mmx-pe
        pe_mmx = os.path.join(td, "mmx_pe.exe")
        r = compile_c(sgcc, mmx_src, pe_mmx, target="pentium-mmx-pe", cwd=td, filename="mmx.c")
        check("compile Win32 PE32 --target=pentium-mmx-pe", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, "--reloc", pe_mmx])
            check("run Win32 PE32 --target=pentium-mmx-pe (--reloc + MMX + EMMS + FPU)",
                  rr.returncode == 0 and "MMX_OK madd=80,320 fv=6.00" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # DOS32 LE --target=pentium-mmx-dos32 (cpu_type == 4!)
        le_mmx = os.path.join(td, "mmx_le.exe")
        r = compile_c(sgcc, mmx_src, le_mmx, target="pentium-mmx-dos32", cwd=td, filename="mmx.c")
        check("compile DOS32 LE --target=pentium-mmx-dos32", r.returncode == 0, r.stderr)
        with open(le_mmx, "rb") as fp:
            l5b = fp.read()
        l5off = struct.unpack_from("<I", l5b, 60)[0]
        l5cpu = struct.unpack_from("<H", l5b, l5off + 8)[0]
        check("DOS32 LE header cpu_type == 4 (Pentium)", l5cpu == 4, f"cpu={l5cpu}")
        rd_l5 = run_cmd([sgcc, "--disasm", le_mmx])
        check("disasm DOS32 LE pentium-mmx shows CPU=Pentium(4), pmaddwd, and emms",
              rd_l5.returncode == 0 and "CPU=Pentium(4)" in rd_l5.stdout
              and "pmaddwd mm0" in rd_l5.stdout and "emms" in rd_l5.stdout,
              rd_l5.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, le_mmx])
            check("run DOS32 LE --target=pentium-mmx-dos32 (Pentium MMX + EMMS + FPU)",
                  rr.returncode == 0 and "MMX_OK madd=80,320 fv=6.00" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

    print(f"\n=== Summary: {PASSED} passed, {FAILED} failed ===")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
