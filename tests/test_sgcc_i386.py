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

    print(f"\n=== Summary: {PASSED} passed, {FAILED} failed ===")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
