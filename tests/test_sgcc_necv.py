#!/usr/bin/env python3
"""NEC V20 / V30 / V25 / V35 / V33 / V53 16-bit x86 extension test suite."""
import argparse
import os
import subprocess
import sys
import tempfile

PASSED = 0
FAILED = 0


def check(name, cond, detail=""):
    global PASSED, FAILED
    if cond:
        PASSED += 1
        print(f"  [PASS] {name}")
    else:
        FAILED += 1
        print(f"  [FAIL] {name}" + (f": {detail}" if detail else ""))


def run_cmd(cmd, cwd=None):
    return subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True, timeout=30)


def compile_c(sgcc, src, out_path, target="x86", extra=None, cwd=None, filename="t.c"):
    src_path = os.path.join(cwd, filename)
    with open(src_path, "w") as fp:
        fp.write(src)
    cmd = [sgcc, f"--target={target}"] + (extra or []) + [src_path, "-o", out_path]
    return run_cmd(cmd, cwd=cwd)


NECV_CORE_C = r'''
#include <stdio.h>
#include <string.h>
#include <necv.h>

int main(void) {
    /* 1. Automatic SET1 / CLR1 / NOT1 from standard C single-bit expressions */
    volatile unsigned short x = 0x0010u;
    unsigned short s = (unsigned short)(x | 0x0020u);   /* SET1 ax, 5 -> 0x0030 */
    unsigned short c = (unsigned short)(s & ~0x0010u);  /* CLR1 ax, 4 -> 0x0020 */
    unsigned short n = (unsigned short)(c ^ 0x0080u);   /* NOT1 ax, 7 -> 0x00A0 */
    if (s != 0x0030u || c != 0x0020u || n != 0x00A0u) return 1;

    /* 2. Explicit TEST1 / SET1 / CLR1 / NOT1 (register CL & immediate) */
    if (__nec_test1(0x00A0u, 5) != 1 || __nec_test1(0x00A0u, 4) != 0) return 2;
    if (__nec_test1_imm(0x00A0u, 7) != 1 || __nec_test1_imm(0x00A0u, 0) != 0) return 3;
    if (__nec_set1(0x0001u, 12) != 0x1001u) return 4;
    if (__nec_clr1(0x1001u, 0) != 0x1000u) return 5;
    if (__nec_not1(0x1000u, 12) != 0x0000u) return 6;
    if (__nec_set1_imm(0x0000u, 15) != 0x8000u) return 7;
    if (__nec_clr1_imm(0x8001u, 15) != 0x0001u) return 8;
    if (__nec_not1_imm(0x0001u, 1) != 0x0003u) return 9;

    /* 3. ROL4 / ROR4 nibble rotation through AL */
    unsigned char nb = 0xABu;
    unsigned char out_hi = __nec_rol4(&nb, 0x0Cu); /* nb -> 0xBC, out -> 0x0A */
    if (nb != 0xBCu || out_hi != 0x0Au) return 10;
    unsigned char out_lo = __nec_ror4(&nb, 0x0Au); /* nb -> 0xAB, out -> 0x0C */
    if (nb != 0xABu || out_lo != 0x0Cu) return 11;

    /* 4. ADD4S / SUB4S / CMP4S packed BCD string arithmetic (6 digits = 3 bytes, LSB first) */
    unsigned char bcd_a[3], bcd_b[3];
    bcd_a[0] = 0x56u; bcd_a[1] = 0x34u; bcd_a[2] = 0x12u; /* 123456 */
    bcd_b[0] = 0x21u; bcd_b[1] = 0x43u; bcd_b[2] = 0x65u; /* 654321 */
    int cy = __nec_add4s(bcd_a, bcd_b, 6);            /* 777777, cy=0 */
    if (cy != 0 || bcd_a[0] != 0x77u || bcd_a[1] != 0x77u || bcd_a[2] != 0x77u) return 12;
    int bw = __nec_sub4s(bcd_a, bcd_b, 6);            /* back to 123456, bw=0 */
    if (bw != 0 || bcd_a[0] != 0x56u || bcd_a[1] != 0x34u || bcd_a[2] != 0x12u) return 13;
    int cmp_eq = __nec_cmp4s(bcd_a, bcd_a, 6);        /* ZF=1 (0x40), CF=0 */
    if ((cmp_eq & 0x41) != 0x40) return 14;
    unsigned char bcd_99[2], bcd_01[2];
    bcd_99[0] = 0x99u; bcd_99[1] = 0x99u;             /* 9999 */
    bcd_01[0] = 0x01u; bcd_01[1] = 0x00u;             /* 0001 */
    if (__nec_add4s(bcd_99, bcd_01, 4) != 1 || bcd_99[0] != 0 || bcd_99[1] != 0) return 15;

    /* 5. INS / EXT variable-length bitfield across byte boundaries */
    unsigned char bits[4];
    bits[0] = 0; bits[1] = 0; bits[2] = 0; bits[3] = 0;
    __nec_ins(bits, 3, 10, 0x02D5u); /* insert 10 bits (0b10_1101_0101) at bit offset 3 */
    unsigned short got = __nec_ext(bits, 3, 10);
    if (got != 0x02D5u) return 16;

    /* 6. Inline asm REPC / REPNC + V33/V53 XA or V25/V35 instructions */
#ifdef __NEC_XA__
    __nec_brkxa(0x60);
    __nec_retxa(0x60);
#endif
#ifdef __SGCC_CPU_V25__
    __nec_fint();
    __nec_movspa();
    __nec_stop();
#endif

    printf("NECV_OK n=%x got=%x\n", (unsigned)n, (unsigned)got);
    return 0;
}
'''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", required=True)
    ap.add_argument("--run-mz", default=None)
    args = ap.parse_args()
    sgcc = os.path.abspath(args.sgcc)
    run_mz = os.path.abspath(args.run_mz) if args.run_mz else None

    with tempfile.TemporaryDirectory() as td:
        print("=== 1. NEC V20/V30/V25/V35/V33/V53 Macros & Guards ===")
        msrc = (
            "#ifdef __SGCC_CPU_186__\nint c186=1;\n#endif\n"
            "#ifdef __SGCC_NEC_V__\nint cnecv=1;\n#endif\n"
            "#ifdef __NEC_V30__\nint cv30=1;\n#endif\n"
            "#ifdef __NEC_V25__\nint cv25=1;\n#endif\n"
            "#ifdef __NEC_V33__\nint cv33=1;\n#endif\n"
            "#ifdef __NEC_V53__\nint cv53=1;\n#endif\n"
            "#ifdef __NEC_8080_EMU__\nint c8080=1;\n#endif\n"
            "#ifdef __NEC_XA__\nint cxa=1;\n#endif\n"
        )
        mp = os.path.join(td, "m.c")
        with open(mp, "w") as fp:
            fp.write(msrc)

        r = run_cmd([sgcc, "--target=x86", "--cpu=v30", "-E", mp])
        check("v30 macros (186 + NEC_V + V30 + 8080_EMU, no XA)",
              r.returncode == 0 and "int c186=1;" in r.stdout and "int cnecv=1;" in r.stdout
              and "int cv30=1;" in r.stdout and "int c8080=1;" in r.stdout
              and "int cxa=1;" not in r.stdout, r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=x86", "--cpu=v25", "-E", mp])
        check("v25 macros (+ NEC_V25, no 8080_EMU / XA)",
              r.returncode == 0 and "int cv25=1;" in r.stdout and "int c8080=1;" not in r.stdout
              and "int cxa=1;" not in r.stdout, r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=x86", "--cpu=v33", "-E", mp])
        check("v33 macros (+ NEC_V33 + NEC_V53 + NEC_XA, no 8080_EMU)",
              r.returncode == 0 and "int cv33=1;" in r.stdout and "int cv53=1;" in r.stdout
              and "int cxa=1;" in r.stdout and "int c8080=1;" not in r.stdout, r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=x86", "--cpu=v53", "-E", mp])
        check("v53 macros (+ NEC_V53 + NEC_XA, no 8080_EMU)",
              r.returncode == 0 and "int cv53=1;" in r.stdout and "int cxa=1;" in r.stdout
              and "int c8080=1;" not in r.stdout, r.stdout + r.stderr)

        # Negative guards
        r = compile_c(sgcc, "#include <necv.h>\nint main(void){return 0;}\n",
                      os.path.join(td, "no_nec.com"), extra=["--cpu=286"], cwd=td, filename="nonec.c")
        check("<necv.h> rejected on --cpu=286", r.returncode != 0)
        for cpu in ("v25", "v33"):
            r = compile_c(sgcc, "#include <necv.h>\nint main(void){ __nec_brkem(0x80); return 0; }\n",
                          os.path.join(td, "no_brkem.com"), extra=[f"--cpu={cpu}"], cwd=td, filename="nobrk.c")
            check(f"BRKEM rejected on {cpu} (8080 mode is V20/V30 only)", r.returncode != 0)
        r = compile_c(sgcc, "#include <necv.h>\nint main(void){ __nec_brkxa(0x60); return 0; }\n",
                      os.path.join(td, "no_xa.com"), extra=["--cpu=v30"], cwd=td, filename="noxa.c")
        check("BRKXA rejected on V30", r.returncode != 0)

        print("=== 2. Codegen, Disasm, Object Link & Emulator Execution ===")
        for cpu in ("v30", "v25", "v33", "v53"):
            com = os.path.join(td, f"nec_{cpu}.com")
            r = compile_c(sgcc, NECV_CORE_C, com, target="x86", extra=[f"--cpu={cpu}"],
                          cwd=td, filename=f"nec_{cpu}.c")
            check(f"compile .COM --cpu={cpu}", r.returncode == 0, r.stderr)
            rd = run_cmd([sgcc, "--disasm", com])
            ok_d = (rd.returncode == 0 and "test1 ax, cl" in rd.stdout
                    and "set1 ax, 05h" in rd.stdout and "clr1 ax, 04h" in rd.stdout
                    and "not1 ax, 07h" in rd.stdout and "rol4 byte ptr" in rd.stdout
                    and "ror4 byte ptr" in rd.stdout and "add4s" in rd.stdout
                    and "sub4s" in rd.stdout and "cmp4s" in rd.stdout
                    and "ins ch, cl" in rd.stdout and "ext ch, cl" in rd.stdout)
            if cpu in ("v33", "v53"):
                ok_d = ok_d and "brkxa 60h" in rd.stdout and "retxa 60h" in rd.stdout
            if cpu == "v25":
                ok_d = ok_d and "fint" in rd.stdout and "movspa" in rd.stdout and "stop" in rd.stdout
            check(f"disasm .COM --cpu={cpu} emits all NEC V instructions", ok_d, rd.stderr)
            if run_mz:
                rr = run_cmd([run_mz, com])
                check(f"exec .COM --cpu={cpu} on run_mz",
                      rr.returncode == 0 and "NECV_OK n=a0 got=2d5" in rr.stdout,
                      f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # Verify V30 BRKEM + inline asm REPC/REPNC disassembly
        asm_v30 = r'''
#include <necv.h>
int main(void) {
    __asm__("repc cmpsb\nrepnc scasb\n");
    __nec_brkem(0x80);
    return 0;
}
'''
        com_brkem = os.path.join(td, "brkem.com")
        r = compile_c(sgcc, asm_v30, com_brkem, target="x86", extra=["--cpu=v30"], cwd=td, filename="brkem.c")
        check("compile V30 BRKEM + REPC/REPNC inline asm", r.returncode == 0, r.stderr)
        rd = run_cmd([sgcc, "--disasm", com_brkem])
        check("disasm V30 emits repc cmpsb, repnc scasb, brkem 80h",
              rd.returncode == 0 and "repc cmpsb" in rd.stdout
              and "repnc scasb" in rd.stdout and "brkem 80h" in rd.stdout, rd.stdout)

        # DOS MZ .EXE (small + large far-data models!) with --cpu=v53
        for model in ("small", "large"):
            exe = os.path.join(td, f"nec_v53_{model}.exe")
            r = compile_c(sgcc, NECV_CORE_C, exe, target="x86-exe",
                          extra=["--cpu=v53", f"--model={model}"], cwd=td, filename=f"v53_{model}.c")
            check(f"compile DOS MZ .EXE --cpu=v53 --model={model}", r.returncode == 0, r.stderr)
            if run_mz:
                rr = run_cmd([run_mz, exe])
                check(f"exec DOS MZ .EXE --cpu=v53 --model={model} on run_mz",
                      rr.returncode == 0 and "NECV_OK n=a0 got=2d5" in rr.stdout,
                      f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # Multi-file ELF32 .o link with --cpu=v33
        o1 = os.path.join(td, "v1.o")
        o2 = os.path.join(td, "v2.o")
        r1 = compile_c(sgcc, "extern unsigned short flip3(unsigned short x);\n#include <stdio.h>\nint main(void){ unsigned short r=flip3(0); printf(\"LV33=%x\\n\", r); return r==8 ? 0 : 1; }\n",
                       o1, target="x86", extra=["--cpu=v33", "-c"], cwd=td, filename="v1.c")
        r2 = compile_c(sgcc, "#include <necv.h>\nunsigned short flip3(unsigned short x){ return __nec_set1_imm(x, 3); }\n",
                       o2, target="x86", extra=["--cpu=v33", "-c"], cwd=td, filename="v2.c")
        lcom = os.path.join(td, "lv33.com")
        rl = run_cmd([sgcc, "-o", lcom, o1, o2])
        check("compile & link multi-file V33 .o -> .COM",
              r1.returncode == 0 and r2.returncode == 0 and rl.returncode == 0,
              r1.stderr + r2.stderr + rl.stderr)
        if run_mz:
            rr = run_cmd([run_mz, lcom])
            check("exec linked V33 .COM on run_mz",
                  rr.returncode == 0 and "LV33=8" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

    print(f"\n=== Summary: {PASSED} passed, {FAILED} failed ===")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
