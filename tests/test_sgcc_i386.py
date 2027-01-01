#!/usr/bin/env python3
"""Comprehensive test suite for sgcc 32-bit Intel 80386 + 80387 backend.
Covers:
  - --target=i386        Linux ELF32 executable (natively executed on Linux x86/x86_64!),
                         ELF32 .o (-c) + multi-file link, flat binary (--fmt=flat), -T script
  - --target=i386-pe     Windows 32-bit PE32 .EXE (CUI & GUI) and .DLL (with .reloc)
  - --target=i386-dos32  DOS32 Linear Executable (LE .EXE for DOS/4GW & DOS/32A)
  - --fpu=387 (default)  Hardware 80387 x87 FPU (arithmetic, NaN, FSQRT/FABS/FSIN/FCOS, printf %f)
  - --fpu=none           Software floating point
  - 互換 CPU（11-16）    C&T Super386 / IBM SLC / Cyrix MII / VIA PadLock / Zhaoxin KaiXian / AMD K7
  - Pentium 4（17）      SSE2（Willamette / Northwood）と SSE3（Prescott）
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

from x86_simd_src import EXPECT, SIMD_C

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

# ----------------------------------------------------------------------
# 11-16. 互換 CPU（C&T / IBM / Cyrix / VIA / Zhaoxin / AMD K7）
# ----------------------------------------------------------------------
# どの CPU でも通る普通の C。固有命令を使わない部分が壊れていないかを、実際に動かして確かめる
GENERIC_C = r"""
#include <stdio.h>
#include <math.h>
static int pick(int a, int b, int c) { return a < b ? c : a; }
int main(void) {
    unsigned int h = 2166136261u;
    int s = 0;
    for (int i = 0; i < 100; i++) { h = (h ^ (unsigned)i) * 16777619u; s += pick(i, 50, 1); }
    double d = sqrt(144.0) + 0.5;
    printf("GEN_OK h=%08x s=%d d=%.2f\n", h, s, d);
    return (s == 3775 && d == 12.5) ? 0 : 1;
}
"""

# 期待値は OpenSSL で求めたもの（エミュレータとは独立）
VEC = {
    "aes ecb": "268590873ef180ab539cf461a5c5f8929995d4a8b9338747"
        "669ac484fc5403efbd050676103fa24406af3108e0d3e00c",
    "sm4 ecb": "0e168fa3436314fe2d115c4c0d35866eca8c9edd1bcec7f9"
        "de228d40f3b2fa63f9218d8b82322afac5ae0b124457ee2e",
    "aes cbc": "29c99ea986fa95edf1f01a6a9ba4b1f9990e43bb4c151b5a"
        "fb7146d2756cde07f0a1d6943fe3ae7c0c1e6b5e9aed7cd0",
    "sm4 cbc": "6f6d295d618165a970ea637fbf76a9ab3c6b46807de441b4"
        "a4606c0c2b1a0446dc7214e6b57c929170b1a5dd01bbb1e5",
    "aes ctr": "65add6f02b741c7cac1397576448c8c1c1fb56883808a109"
        "0f1fca7ba952ca36319b63ae835de689e0a3a26978ac103d",
    "sm4 ctr": "4d74385afe55fea78dcdd984340b365705b5f53dd7d45b25"
        "82d758a2d0ee31e6dc6920fde7d1bb2c2f8d04cbf2e68e34",
    "aes cfb": "65add6f02b741c7cac1397576448c8c119414d533dd8e8b8"
        "774e632d1a8e7b205e5bf325a6f976afedeb214739c8acbc",
    "sm4 cfb": "4d74385afe55fea78dcdd984340b3657cd91ba4996756a7b"
        "653a61bef80931c327b9d40190f9838c82e145f4cd6a19b9",
    "aes ofb": "65add6f02b741c7cac1397576448c8c11d1b1832d94311f6"
        "a0dcdcd6360454763c228346733d1b357407cf50bab99d98",
    "sm4 ofb": "4d74385afe55fea78dcdd984340b36575886369a2c2f0aec"
        "d8613e557b3d038ba5ff8d662e031b72305b242c2296cf64",
    "aes ecb key2": "c77d42d277d1101ab4bd7daa884f77142a5d531f1cd6b7b5"
        "344a6e446a0a85a89b97cc3d64afe9489b72a7bf990fcb1f",
    "sha1": "dcba54c94108c1b0d2d3bae99a6025764b786d60",
    "sha256": "dc92693dc48fac6684b522b0e01cd7ecc2f00f80d024d9822b9985b5ec23fd30",
    "sm3": "01daa9d58cf8328a48bd0032c137d87586071790cabd6126b7862abbf77cfd91",
}

CRYPT_COMMON_C = r"""
#include <stdio.h>
static unsigned char raw[2048];
static unsigned char key1[16], key2[16], src[48], out[48], back[48], iv[16];
static unsigned char *al(unsigned off) { return (unsigned char *)(((unsigned)raw + 15u) & ~15u) + off; }
static void hex(const char *tag, const unsigned char *p, int n) {
    printf("%s ", tag);
    for (int i = 0; i < n; i++) printf("%02x", p[i]);
    printf("\n");
}
static void hexw(const char *tag, const unsigned int *w, int n) {
    printf("%s ", tag);
    for (int i = 0; i < n; i++) printf("%08x", w[i]);
    printf("\n");
}
static int same(const unsigned char *a, const unsigned char *b, int n) {
    for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}
static void setup(void) {
    for (int i = 0; i < 16; i++) { key1[i] = i; key2[i] = 16 + i; iv[i] = 0xF0 + i; }
    for (int i = 0; i < 48; i++) src[i] = (unsigned char)(i * 7 + 3);
}
"""

VIA_ACE_C = CRYPT_COMMON_C + r"""
#include <viapadlock.h>
#define RT(tag, fn) \
    fn(out, src, key1, iv, enc, 3); hex("aes " tag, out, 48); \
    fn(back, out, key1, iv, dec, 3); if (!same(back, src, 48)) return 10;
int main(void) {
    unsigned char rnd[8];
    setup();
    unsigned int *enc = (unsigned int *)al(0), *dec = (unsigned int *)al(16);
    enc[0] = VIA_CW_AES128_ENC; dec[0] = VIA_CW_AES128_DEC;
    unsigned int st = __via_xstore(rnd, 0);
    printf("rng %u %02x%02x\n", st & 15u, rnd[0], rnd[7]);
    __via_xcrypt_ecb(out, src, key1, enc, 3); hex("aes ecb", out, 48);
    __via_xcrypt_ecb(back, out, key1, dec, 3); if (!same(back, src, 48)) return 2;
    // 鍵を替えた直後に、前の鍵が使い回されないこと
    __via_xcrypt_ecb(out, src, key2, enc, 3); hex("aes ecb key2", out, 48);
    RT("cbc", __via_xcrypt_cbc)
    RT("ofb", __via_xcrypt_ofb)
    RT("cfb", __via_xcrypt_cfb)
#ifdef __VIA_PADLOCK_ACE2__
    RT("ctr", __via_xcrypt_ctr)
#endif
#ifdef __VIA_PADLOCK_PHE__
    unsigned char msg[90];
    unsigned int *h = (unsigned int *)al(64);
    for (int i = 0; i < 90; i++) msg[i] = "abc"[i % 3];
    VIA_SHA1_INIT(h);   __via_xsha1(h, msg, 90);   hexw("sha1", h, 5);
    VIA_SHA256_INIT(h); __via_xsha256(h, msg, 90); hexw("sha256", h, 8);
#endif
#ifdef __VIA_PADLOCK_PMM__
    // M = 2^256 - 189, R = 2^256 なので MONTMUL(a, 189*b mod M) = a*b mod M（R mod M = 189）
    unsigned int *a = (unsigned int *)al(256), *b = (unsigned int *)al(288), *r = (unsigned int *)al(320);
    unsigned int *m = (unsigned int *)al(352), *t = (unsigned int *)al(384), param[6];
    for (int i = 0; i < 8; i++) { a[i] = b[i] = r[i] = 0; m[i] = 0xFFFFFFFFu; }
    m[0] = 0xFFFFFF43u; a[0] = 0x89ABCDEFu; b[0] = 1000003u * 189u;
    unsigned int inv = 1;
    for (int i = 0; i < 5; i++) inv *= 2u - m[0] * inv;
    param[0] = 0u - inv; param[1] = (unsigned)a; param[2] = (unsigned)b;
    param[3] = (unsigned)r; param[4] = (unsigned)m; param[5] = (unsigned)t;
    __via_montmul(param, 256);
    unsigned long long want = (unsigned long long)0x89ABCDEFu * 1000003u;
    printf("montmul %d\n", r[0] == (unsigned)want && r[1] == (unsigned)(want >> 32) && r[2] == 0 && r[7] == 0);
#endif
    printf("VIA_DONE\n");
    return 0;
}
"""

VIA_ALT_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <viapadlock.h>
static void entry(void) { printf("ALT_ENTRY\n"); exit(0); }
int main(void) { __via_altinst((void *)entry); return 7; }
"""

ZX_C = CRYPT_COMMON_C + r"""
#include <zhaoxingmi.h>
#define RT(tag, mode) \
    __zx_sm4(out, src, key1, iv, ZX_SM4_ENC | (mode), 3); hex("sm4 " tag, out, 48); \
    __zx_sm4(back, out, key1, iv, ZX_SM4_DEC | (mode), 3); if (!same(back, src, 48)) return 10;
int main(void) {
    unsigned char msg[90];
    setup();
    RT("ecb", ZX_SM4_ECB)
    RT("cbc", ZX_SM4_CBC)
    RT("cfb", ZX_SM4_CFB)
    RT("ofb", ZX_SM4_OFB)
    RT("ctr", ZX_SM4_CTR)
    unsigned int *h = (unsigned int *)al(0);
    for (int i = 0; i < 90; i++) msg[i] = "abc"[i % 3];
    ZX_SM3_INIT(h); __zx_sm3(h, msg, 90); hex("sm3", (unsigned char *)h, 32);

    // M = 2^255 - 19（素数）: a^(M-1) mod M = 1、3^5 = 243
    unsigned int *a = (unsigned int *)al(128), *b = (unsigned int *)al(160), *r = (unsigned int *)al(192);
    unsigned int *m = (unsigned int *)al(224), *s = (unsigned int *)al(256);
    for (int i = 0; i < 8; i++) { a[i] = b[i] = 0; m[i] = 0xFFFFFFFFu; }
    m[0] = 0xFFFFFFEDu; m[7] = 0x7FFFFFFFu;
    for (int i = 0; i < 40; i++) s[i] = 0xDEADBEEFu;
    a[0] = 3; b[0] = 5;
    __zx_xmodexp(r, a, b, m, s, 256); printf("xmodexp %u %u\n", r[0], r[7]);
    __zx_montmul2(r, a, b, m, s, 256); printf("montmul2 %u %u\n", r[0], r[7]);
    a[0] = 123456789u;
    for (int i = 0; i < 8; i++) b[i] = m[i];
    b[0]--;
    __zx_xmodexp(r, a, b, m, s, 256); printf("fermat %u %u\n", r[0], r[7]);

    zx_sm2_regs_t g;
    g.eax = 0xF0u; g.ebx = 0x0Fu; g.ecx = 100u; g.esi = 23u; g.edi = 0xFFFF0000u;
    unsigned int st = __zx_sm2(ZX_SM2_SIGN, &g);
    printf("sm2 %x %x %x %u %u %x\n", st, g.eax, g.ebx, g.ecx, g.esi, g.edi);
    st = __zx_sm2(ZX_SM2_VERIFY, &g);
    printf("sm2fail %d\n", (st & ZX_SM2_FAILED) != 0);
    printf("ZX_DONE\n");
    return 0;
}
"""

IBM_C = r"""
#include <stdio.h>
#include <ibmslc.h>
int main(void) {
    __ibm_wrmsr(IBM_MSR_OPERATION, 0x123456789ABCDEF0ull);
    __ibm_wrmsr(IBM_MSR_CACHE_REGION, 0x00000001FFFF0000ull);
    unsigned long long a = __ibm_rdmsr(IBM_MSR_OPERATION), b = __ibm_rdmsr(IBM_MSR_CACHE_REGION);
#ifdef __IBM_486SLC2__
    __ibm_wbinvd(); __ibm_invd();
#endif
#ifdef __IBM_BLUE_LIGHTNING__
    __ibm_wrmsr(IBM_MSR_CONTROL, 5ull);
    if (__ibm_rdmsr(IBM_MSR_CONTROL) != 5ull) return 3;
#endif
    printf("IBM_OK %08x%08x %08x%08x\n", (unsigned)(a >> 32), (unsigned)a, (unsigned)(b >> 32), (unsigned)b);
    return 0;
}
"""
IBM_OUT = "IBM_OK 123456789abcdef0 00000001ffff0000"


# MMX 拡張（SSE の整数部分）。どちらのヘッダからでも同じ名前で使える
MMXEXT_BODY_C = r"""
static int lo(__m64 m) { return _mm_cvtsi64_si32(m); }
static int hi(__m64 m) { return _mm_cvtsi64_si32(_mm_srli_si64(m, 32)); }
static int mmxext(void) {
    __m64 a = _mm_set_pi16(4, -3, 2, (short)0x8001), b = _mm_set_pi16(1, 5, -7, 0x7FFF);
    int r = 0;
    if (_mm_extract_pi16(a, 0) != 0x8001 || _mm_extract_pi16(a, 2) != 0xFFFD || _mm_extract_pi16(a, 3) != 4) r = 1;
    __m64 c = _mm_insert_pi16(a, 0x1234, 1);
    if (!r && (lo(c) != 0x12348001 || hi(c) != 0x0004FFFD)) r = 2;
    c = _mm_max_pi16(a, b);
    if (!r && (lo(c) != 0x00027FFF || hi(c) != 0x00040005)) r = 3;
    c = _mm_min_pi16(a, b);
    if (!r && (lo(c) != (int)0xFFF98001 || hi(c) != 0x0001FFFD)) r = 4;
    c = _mm_shuffle_pi16(a, 0x1B);
    if (!r && (lo(c) != (int)0xFFFD0004 || hi(c) != (int)0x80010002)) r = 5;
    c = _mm_mulhi_pu16(a, b); /* 8001h * 7FFFh = 3FFF_FFFFh */
    if (!r && (lo(c) & 0xFFFF) != 0x3FFF) r = 6;
    c = _mm_sad_pu8(_mm_set1_pi8(9), _mm_set_pi8(9, 9, 9, 9, 10, 8, 0, 19));
    if (!r && (lo(c) != 1 + 1 + 9 + 10 || hi(c) != 0)) r = 7;
    if (!r && _mm_movemask_pi8(_mm_set_pi8(-1, 0, 0, -1, 0, 0, -1, 0)) != 0x92) r = 8;
    c = _mm_avg_pu8(_mm_set1_pi8(4), _mm_set1_pi8(7));
    if (!r && lo(c) != 0x06060606) r = 9;
    __m64 cell;
    char buf[8];
    for (int i = 0; i < 8; i++) buf[i] = '.';
    _mm_stream_pi(&cell, b);
    _mm_maskmove_si64(_mm_set1_pi8('X'), _mm_set_pi8(-1, 0, 0, 0, -1, -1, 0, -1), buf);
    _mm_sfence();
    _mm_prefetch(buf, _MM_HINT_NTA);
    if (!r && (lo(cell) != lo(b) || hi(cell) != hi(b))) r = 10;
    char want[9] = "X.XX...X";
    for (int i = 0; i < 8; i++) if (!r && buf[i] != want[i]) r = 11;
    _mm_empty();
    return r;
}
"""
K7_EXT_C = r"""
#include <stdio.h>
#include <mm3dnow.h>
""" + MMXEXT_BODY_C + r"""
int main(void) {
    float f[2];
    int r = mmxext();
    if (r) { printf("MMXEXT_NG %d\n", r); return r; }
    __m64 a = _m_from_float2(7.0f, 3.0f), b = _m_from_float2(2.0f, 10.0f);
    *(__m64 *)f = _m_pswapd(_m_pfpnacc(_m_pfmul(a, b), a)); /* [30,14] -> [30-14, 3+7] -> swap */
    _m_femms();
    printf("K7_OK %.0f %.0f\n", f[0], f[1]);
    return 0;
}
"""
XP_EXT_C = r"""
#include <stdio.h>
#include <xmmintrin.h>
#include <mm3dnow.h>
""" + MMXEXT_BODY_C + r"""
int main(void) {
    float f[2], v[4];
    int r = mmxext();
    if (r) { printf("MMXEXT_NG %d\n", r); return r; }
    *(__m64 *)f = _m_pfadd(_m_from_float2(1.5f, 2.5f), _m_from_float2(1.0f, 1.0f));
    _m_femms();
    _mm_storeu_ps(v, _mm_mul_ps(_mm_set_ps(4.0f, 3.0f, 2.0f, 1.0f), _mm_set1_ps(f[0])));
    printf("XP_OK %.1f %.1f %.1f %.1f\n", v[0], v[1], v[2], v[3]);
    return 0;
}
"""
P3_EXT_C = "#include <stdio.h>\n#include <xmmintrin.h>\n" + MMXEXT_BODY_C + \
    "int main(void) { int r = mmxext(); printf(\"P3_EXT %d\\n\", r); return r; }\n"


def test_vendor_cpus(sgcc, run_pe32, native_elf, td):
    def write(name, text):
        p = os.path.join(td, name)
        with open(p, "w") as f:
            f.write(text)
        return p

    def macros(target, extra=()):
        r = run_cmd([sgcc, f"--target={target}", *extra, "-E", write("vm.c", "".join(
            f"#ifdef {m}\nint has{m};\n#endif\n" for m in ALL_MACROS))])
        return {m for m in ALL_MACROS if f"int has{m};" in r.stdout} if r.returncode == 0 else None

    def check_macros(target, want, extra=()):
        got = macros(target, extra)
        check(f"{target}{' ' + ' '.join(extra) if extra else ''} macros: {' '.join(sorted(want))}",
              got == set(want), f"got {got}")

    def reject(name, target, src, extra=None):
        r = compile_c(sgcc, src, os.path.join(td, "rej.elf"), target=target, extra=extra, cwd=td, filename="rej.c")
        check(name, r.returncode != 0 and "error" in (r.stdout + r.stderr).lower(), "expected an error")

    def disasm(path, *opts):
        r = run_cmd([sgcc, *opts, "--disasm", path])
        return r.stdout if r.returncode == 0 else ""

    # sgcc の逆アセンブル行「番地: バイト列  ニーモニック」に、この組があるか
    def has_insn(text, code, mnem):
        return any(f": {code}  {mnem}" in ln and ln.rstrip().endswith(mnem) for ln in text.splitlines())

    def generic(targets):
        """普通の C を ELF32 / PE32 / DOS32 LE と、複数 .o のリンクで動かす"""
        for t in targets:
            elf = os.path.join(td, f"g_{t}.elf")
            r = compile_c(sgcc, GENERIC_C, elf, target=t, cwd=td, filename="gen.c")
            ok = r.returncode == 0
            if ok and native_elf:
                rr = run_cmd([elf])
                ok = rr.returncode == 0 and "GEN_OK h=" in rr.stdout and "s=3775 d=12.50" in rr.stdout
            check(f"{t}: generic C (ELF32, exec)", ok, r.stderr)
            for suf, opt in (("-pe", ["--reloc"]), ("-dos32", [])):
                exe = os.path.join(td, f"g_{t}{suf}.exe")
                r = compile_c(sgcc, GENERIC_C, exe, target=t + suf, cwd=td, filename="gen.c")
                ok, det = r.returncode == 0, r.stderr
                if ok and run_pe32:
                    rr = run_cmd([run_pe32, *opt, exe])
                    ok, det = rr.returncode == 0 and "s=3775 d=12.50" in rr.stdout, rr.stdout + rr.stderr
                check(f"{t}{suf}: generic C (exec)", ok, det)
            o1, o2, lnk = (os.path.join(td, f"l_{t}{x}") for x in ("a.o", "b.o", ".elf"))
            r1 = compile_c(sgcc, "#include <stdio.h>\nint twice(int);\nint main(void){printf(\"L=%d\\n\", twice(21)); return 0;}\n",
                           o1, target=t, extra=["-c"], cwd=td, filename="la.c")
            r2 = compile_c(sgcc, "int twice(int a){return a * 2;}\n", o2, target=t, extra=["-c"], cwd=td, filename="lb.c")
            rl = run_cmd([sgcc, "-o", lnk, o1, o2])
            ok = r1.returncode == 0 and r2.returncode == 0 and rl.returncode == 0
            if ok and native_elf:
                ok = "L=42" in run_cmd([lnk]).stdout
            check(f"{t}: link two .o (target taken from e_flags) & exec", ok, r1.stderr + r2.stderr + rl.stderr)

    def run_exe(name, src, target, expect, extra=None):
        """固有命令を使う C を PE32（--reloc）と DOS32 LE で、エミュレーションつきで動かす"""
        for suf, opt in (("-pe", ["--reloc"]), ("-dos32", [])):
            exe = os.path.join(td, "vx.exe")
            r = compile_c(sgcc, src, exe, target=target + suf, extra=extra, cwd=td, filename="vx.c")
            ok, det = r.returncode == 0, r.stderr
            if ok and run_pe32:
                rr = run_cmd([run_pe32, *opt, exe])
                lines = rr.stdout.splitlines()
                missing = [e for e in expect if e not in lines]
                ok, det = rr.returncode == 0 and not missing, f"rc={rr.returncode} missing={missing} err={rr.stderr}"
            check(f"{target}{suf}: {name}", ok, det)

    r = run_cmd([sgcc, "--list-targets"])
    names = {ln.split()[0] for ln in r.stdout.splitlines() if ln.strip()}
    want = {t + s for t in ("ct386", "ibm386slc", "ibm486slc2", "cyrix-mii", "via-c3", "via-c7", "via-nano", "kaixian")
            for s in ("", "-pe", "-dos32")}
    check("list-targets includes all compatible-CPU targets", want <= names, f"missing {want - names}")

    print("=== 11. Chips and Technologies Super386 (SuperState V) ===")
    check_macros("ct386", ["__SGCC_CT386__"])
    check_macros("i386", ["__SGCC_CT386__"], ["--cpu=super386"])
    reject("<ct386.h> rejected on i386", "i386", "#include <ct386.h>\nint main(void){return 0;}\n")
    reject("no <mmintrin.h> on ct386", "ct386", "#include <mmintrin.h>\nint main(void){return 0;}\n")
    ct_asm = {"rarf1": "3C", "rarf2": "3D", "rarf3": "3E", "epic": "1E", "ltlb": "F0", "rct": "F1", "wct": "F2",
              "rcd": "F3", "wcd": "F4", "rtlbpa": "F5", "rtlbla": "F6", "lcfg": "F7", "scfg": "F8", "rgpr": "F9",
              "rarf0": "FA", "rarfe": "FB", "wgpr": "FD", "warfe": "FE"}
    ct_src = ("#include <ct386.h>\nunsigned ver(void){ return __ct_scall(CT_SCALL_CPU_VERSION); }\n"
              "void leave(void){ __ct_sret(); __ct_sresume(); __ct_svector(); }\n"
              "void ssv(void){ __asm__(\"" + "\\n".join(ct_asm) + "\"); }\nint main(void){ return 0; }\n")
    obj = os.path.join(td, "ct.o")
    r = compile_c(sgcc, ct_src, obj, target="ct386", extra=["-c", "-O0"], cwd=td, filename="ct.c")
    d = disasm(obj)
    want = [("0F 18 C0", "scall eax"), ("0F 19", "sret"), ("0F 1A", "sresume"), ("0F 1B", "svector")]
    want += [(f"0F {v}", k) for k, v in ct_asm.items()]
    miss = [w for w in want if not has_insn(d, *w)]
    check("ct386 .o: all 22 Super386 opcodes & mnemonics", r.returncode == 0 and not miss, f"{r.stderr} missing={miss}")
    pe = os.path.join(td, "ct.exe")
    r = compile_c(sgcc, ct_src, pe, target="ct386-pe", extra=["-O0"], cwd=td, filename="ct.c")
    check("PE32 has no CPU tag: scfg shown only with --target=ct386, else psubb",
          r.returncode == 0 and "scfg" in disasm(pe, "--target=ct386") and "scfg" not in disasm(pe), r.stderr)
    generic(["ct386"])

    print("=== 12. IBM 386SLC / 486SLC2 / Blue Lightning ===")
    check_macros("ibm386slc", ["__SGCC_IBM_SLC__", "__IBM_386SLC__"])
    check_macros("ibm486slc2", ["__SGCC_IBM_SLC__", "__IBM_486SLC2__"])
    check_macros("ibm486slc2", ["__SGCC_IBM_SLC__", "__IBM_486SLC2__", "__IBM_BLUE_LIGHTNING__"], ["--cpu=bluelightning"])
    reject("<ibmslc.h> rejected on i486", "i486", "#include <ibmslc.h>\nint main(void){return 0;}\n")
    reject("WBINVD rejected on ibm386slc", "ibm386slc",
           "#include <ibmslc.h>\nvoid __ibm_wbinvd(void);\nint main(void){ __ibm_wbinvd(); return 0;}\n")
    run_exe("RDMSR/WRMSR round trip", IBM_C, "ibm386slc", [IBM_OUT])
    run_exe("RDMSR/WRMSR/INVD/WBINVD", IBM_C, "ibm486slc2", [IBM_OUT])
    run_exe("Blue Lightning MSR 1004h", IBM_C, "ibm486slc2", [IBM_OUT], ["--cpu=bluelightning"])
    generic(["ibm386slc", "ibm486slc2"])

    print("=== 13. Cyrix 6x86MX / MII (EMMI) ===")
    check_macros("cyrix-mii", ["__SGCC_CYRIX_EMMI__", "__MMX__", "__i686__"])
    reject("<cyrixmmx.h> rejected on pentium-mmx", "pentium-mmx", "#include <cyrixmmx.h>\nint main(void){return 0;}\n")
    reject("<xmmintrin.h> rejected on cyrix-mii", "cyrix-mii", "#include <xmmintrin.h>\nint main(void){return 0;}\n")
    two = {"_mm_ave_pu8": ("50", "paveb"), "_mm_addsiw": ("51", "paddsiw"), "_mm_mag_pi16": ("52", "pmagw"),
           "_mm_subsiw": ("55", "psubsiw"), "_mm_mulhrw_cyrix": ("59", "pmulhrwc"), "_mm_mulhriw": ("5D", "pmulhriw")}
    three = {"_mm_dist_pu8": ("54", "pdistib"), "_mm_mvzb": ("58", "pmvzb"), "_mm_mvnzb": ("5A", "pmvnzb"),
             "_mm_mvlzb": ("5B", "pmvlzb"), "_mm_mvgezb": ("5C", "pmvgezb"), "_mm_machriw": ("5E", "pmachriw")}
    cx = "#include <cyrixmmx.h>\n"
    cx += "".join(f"__m64 f{k}(__m64 a, __m64 b){{ return {k}(a, b); }}\n" for k in two)
    cx += "".join(f"__m64 f{k}(__m64 a, __m64 b, __m64 c){{ return {k}(a, b, c); }}\n" for k in three)
    cx += "void smm(void){ __cyrix_smint(); __cyrix_wrshr(__cyrix_rdshr()); }\nint main(void){ return 0; }\n"
    obj = os.path.join(td, "cx.o")
    r = compile_c(sgcc, cx, obj, target="cyrix-mii", extra=["-c"], cwd=td, filename="cx.c")
    d = disasm(obj).splitlines()
    miss = [m for op, m in list(two.values()) + list(three.values())
            if not any(f": 0F {op} " in ln and f"  {m} mm" in ln and "qword ptr" in ln for ln in d)]
    check("cyrix-mii .o: all 12 EMMI opcodes with memory operands", r.returncode == 0 and not miss,
          f"{r.stderr} missing={miss}")
    check("cyrix-mii .o: SMINT / RDSHR / WRSHR", all(any(x in ln for ln in d) for x in
          ("0F 38  smint", "0F 36 C0  rdshr eax", "0F 37 C0  wrshr eax")))
    sse = ("#include <xmmintrin.h>\n__m128 g(__m128 a, __m128 b){ return _mm_sqrt_ps(_mm_mul_ps(_mm_add_ps(a, b), b)); }\n"
           "int main(void){ return 0; }\n")
    obj = os.path.join(td, "sse.o")
    r = compile_c(sgcc, sse, obj, target="pentium3", extra=["-c"], cwd=td, filename="sse.c")
    d = disasm(obj)
    check("pentium3 .o: SSE is not mistaken for EMMI", r.returncode == 0 and "mulps" in d and
          not any(m in d for _, m in list(two.values()) + list(three.values())), d[:400])
    generic(["cyrix-mii"])

    print("=== 14. VIA C3 (Nehemiah) / C7 / Nano (PadLock) ===")
    pl = ["__VIA__", "__VIA_PADLOCK__", "__MMX__", "__SSE__", "__i686__"]
    c7 = pl + ["__VIA_PADLOCK_ACE2__", "__VIA_PADLOCK_PHE__", "__VIA_PADLOCK_PMM__"]
    check_macros("via-c3", pl + ["__VIA_C3__"])
    check_macros("via-c7", c7 + ["__VIA_C7__"])
    check_macros("via-nano", c7 + ["__VIA_NANO__"])
    reject("<viapadlock.h> rejected on pentium3", "pentium3", "#include <viapadlock.h>\nint main(void){return 0;}\n")
    reject("XSHA1 rejected on via-c3", "via-c3", "#include <viapadlock.h>\nvoid __via_xsha1(void *, const void *, unsigned);\n"
           "int main(void){ __via_xsha1(0, 0, 0); return 0;}\n")
    reject("ALTINST rejected on via-c7", "via-c7", "#include <viapadlock.h>\nvoid __via_altinst(void *);\n"
           "int main(void){ __via_altinst(0); return 0;}\n")
    aes = lambda *ms: ["rng 8 a56e"] + [f"aes {m} {VEC['aes ' + m]}" for m in ms] + ["VIA_DONE"]
    full = aes("ecb", "ecb key2", "cbc", "cfb", "ofb", "ctr") + [f"{h} {VEC[h]}" for h in ("sha1", "sha256")] + ["montmul 1"]
    run_exe("XSTORE + AES (ECB/CBC/CFB/OFB)", VIA_ACE_C, "via-c3", aes("ecb", "ecb key2", "cbc", "cfb", "ofb"))
    for t in ("via-c7", "via-nano"):
        run_exe("XSTORE + AES (+CTR) + SHA-1/256 + MONTMUL", VIA_ACE_C, t, full)
    run_exe("ALTINST jumps to EAX", VIA_ALT_C, "via-c3", ["ALT_ENTRY"])
    generic(["via-c3", "via-c7", "via-nano"])

    print("=== 15. Zhaoxin KaiXian (PadLock + GMI) ===")
    zm = ["__ZHAOXIN__", "__KAIXIAN__", "__SGCC_ZHAOXIN_GMI__", "__ZHAOXIN_GMI__", "__ZHAOXIN_SM2__",
          "__ZHAOXIN_SM3__", "__ZHAOXIN_SM4__"]
    check_macros("kaixian", [m for m in c7 if m != "__VIA__"] + zm)
    reject("<zhaoxingmi.h> rejected on via-nano", "via-nano", "#include <zhaoxingmi.h>\nint main(void){return 0;}\n")
    run_exe("SM4 (5 modes) + SM3 + XMODEXP + MONTMUL2 + SM2 registers", ZX_C, "kaixian",
            [f"sm4 {m} {VEC['sm4 ' + m]}" for m in ("ecb", "cbc", "cfb", "ofb", "ctr")] +
            [f"sm3 {VEC['sm3']}", "xmodexp 243 0", "montmul2 15 0", "fermat 1 0",
             "sm2 4 ff f 123 23 ffff", "sm2fail 1", "ZX_DONE"])
    run_exe("PadLock (AES/SHA/MONTMUL) on KaiXian", VIA_ACE_C, "kaixian", full)
    zasm = {"sm2": "F2 0F A6 C0", "xsha384": "F3 0F A6 D8", "xsha512": "F3 0F A6 E0", "ccs_hash": "F3 0F A6 E8",
            "montmul2": "F3 0F A6 F0", "xmodexp": "F3 0F A6 F8", "ccs_encrypt": "F3 0F A7 F0", "xrng2": "F3 0F A7 F8"}
    obj = os.path.join(td, "zx.o")
    r = compile_c(sgcc, "int main(void){ __asm__(\"" + "\\n".join(zasm) + "\"); return 0; }\n", obj,
                  target="kaixian", extra=["-c"], cwd=td, filename="zxa.c")
    d = disasm(obj)
    miss = [k for k, v in zasm.items() if not (has_insn(d, v, k) or has_insn(d, v, "rep " + k))]
    check("kaixian .o: Zhaoxin opcodes & mnemonics", r.returncode == 0 and not miss, f"{r.stderr} missing={miss}")
    generic(["kaixian"])

    print("=== 16. AMD Athlon / Athlon XP (K7) ===")
    r = run_cmd([sgcc, "--list-targets"])
    check("list-targets includes athlon*, athlon-xp*",
          {t + e for t in ("athlon", "athlon-xp") for e in ("", "-pe", "-dos32")} <= {ln.split()[0] for ln in r.stdout.splitlines() if ln.strip()})
    k7 = ["__MMX__", "__3dNOW__", "__3dNOW_A__", "__athlon__", "__i686__"]
    check_macros("athlon", k7)
    check_macros("athlon-xp", k7 + ["__athlon_sse__", "__SSE__"])
    check_macros("athlon-mp", k7 + ["__athlon_sse__", "__SSE__"])
    check_macros("athlon", k7 + ["__athlon_sse__", "__SSE__"], ["--cpu=athlon-4"])
    check_macros("i386", k7, ["--cpu=duron"])
    check_macros("athlon-xp", ["__MMX__", "__3dNOW__"], ["--cpu=k6-2"])
    reject("<xmmintrin.h> rejected on athlon (no SSE)", "athlon", "#include <xmmintrin.h>\nint main(void){return 0;}\n")
    reject("MMX extensions rejected on k6-2+", "k6-2+", "#include <mm3dnow.h>\nint __builtin_ia32_pextrw(__m64 a, int n);\n"
           "int main(void){ __m64 a = _mm_set1_pi8(1); return __builtin_ia32_pextrw(a, 0); }\n")
    run_exe("MMX extensions + 3DNow!+", K7_EXT_C, "athlon", ["K7_OK 10 16"])
    run_exe("MMX extensions + 3DNow! + SSE", XP_EXT_C, "athlon-xp", ["XP_OK 3.5 7.0 10.5 14.0"])
    run_exe("MMX extensions via <xmmintrin.h>", P3_EXT_C, "pentium3", ["P3_EXT 0"])
    obj = os.path.join(td, "k7.o")
    r = compile_c(sgcc, K7_EXT_C, obj, target="athlon", extra=["-c"], cwd=td, filename="k7.c")
    d = disasm(obj)
    miss = [m for m in ("pextrw eax, mm0, 02h", "pinsrw mm0, ecx, 01h", "movntq qword ptr [eax], mm0", "maskmovq mm0, mm1",
                        "pmulhuw", "psadbw", "pshufw", "sfence", "prefetchnta", "pswapd", "pfpnacc", "femms") if m not in d]
    check("athlon .o: disassembly of MMX extensions and 3DNow!+", r.returncode == 0 and not miss, f"{r.stderr} missing={miss}")
    d = disasm(os.path.join(td, "g_athlon.elf")) if generic(["athlon", "athlon-xp"]) is None else ""
    check("athlon uses P6 CMOVcc / FUCOMIP", "cmov" in d and "fucomip" in d)

    print("=== 17. Intel Pentium 4 (SSE2) / Prescott (SSE3) ===")
    r = run_cmd([sgcc, "--list-targets"])
    check("list-targets includes pentium4*, prescott*",
          {t + e for t in ("pentium4", "prescott") for e in ("", "-pe", "-dos32")} <= {ln.split()[0] for ln in r.stdout.splitlines() if ln.strip()})
    p4 = ["__MMX__", "__SSE__", "__SSE2__", "__pentium4__", "__i686__"]
    check_macros("pentium4", p4)
    check_macros("prescott", p4 + ["__SSE3__", "__prescott__"])
    for alias in ("northwood", "p4-pe", "pentium-m-dos32"):
        check_macros(alias, p4)
    check_macros("yonah", p4 + ["__SSE3__", "__prescott__"])
    check_macros("i386", p4, ["--cpu=willamette"])
    check_macros("prescott", ["__MMX__", "__SSE__", "__i686__"], ["--cpu=pentium3"])
    reject("<emmintrin.h> rejected on pentium3", "pentium3", "#include <emmintrin.h>\nint main(void){return 0;}\n")
    reject("<pmmintrin.h> rejected on pentium4", "pentium4", "#include <pmmintrin.h>\nint main(void){return 0;}\n")
    reject("<tmmintrin.h> rejected on prescott", "prescott", "#include <tmmintrin.h>\nint main(void){return 0;}\n")
    reject("immediate operand must be a constant", "pentium4", "#include <emmintrin.h>\nint main(int n, char **v){\n"
           "__m128i a = _mm_shuffle_epi32(_mm_set1_epi32(n), n); return _mm_cvtsi128_si32(a); }\n")
    for t, feats in (("pentium4", ["SSE2"]), ("prescott", ["SSE2", "SSE3"])):
        want = [ln for f in feats for ln in EXPECT[f]]
        for o in ("-O0", "-O1", "-Os"):
            run_exe(f"SIMD results {o}", SIMD_C, t, want, [o])
            elf = os.path.join(td, "p4.elf")
            r = compile_c(sgcc, SIMD_C, elf, target=t, extra=[o], cwd=td, filename="p4.c")
            ok, det = r.returncode == 0, r.stderr
            if ok and native_elf:
                got = run_cmd([elf]).stdout.splitlines()
                ok, det = sorted(got) == sorted(want), str([ln for ln in want if ln not in got])
            check(f"{t}: SIMD results {o} (ELF32, native)", ok, det)
    # -O0 では _MM_SHUFFLE(...) が式のまま届く（以前は黙って 0 になっていた）
    run_exe("constant expression as immediate at -O0", """#include <stdio.h>
#include <xmmintrin.h>
int main(void){ __m128 a = _mm_setr_ps(1, 2, 3, 4); float f[4]; a = _mm_shuffle_ps(a, a, _MM_SHUFFLE(0, 1, 2, 3));
 _mm_storeu_ps(f, a); printf("IMM %d%d%d%d\\n", (int)f[0], (int)f[1], (int)f[2], (int)f[3]); return 0; }
""", "pentium3", ["IMM 4321"], ["-O0"])
    obj = os.path.join(td, "p4.o")
    r = compile_c(sgcc, SIMD_C, obj, target="prescott", extra=["-c"], cwd=td, filename="p4.c")
    d = disasm(obj)
    miss = [m for m in ("paddq xmm0, xmm1", "pshufd xmm0, xmm0, 1Bh", "pslldq xmm0, 05h", "maskmovdqu xmm0, xmm1", "cvtpd2ps", "sqrtpd",
                        "divsd xmm0, xmm1", "cmpltpd", "comisd", "haddpd", "addsubps", "movddup", "lddqu xmm0, xmmword ptr [eax]")
            if m not in d]
    check("prescott .o: disassembly of SSE2 / SSE3", r.returncode == 0 and not miss, f"{r.stderr} missing={miss}")
    generic(["pentium4", "prescott"])


ALL_MACROS = ["__SGCC_CT386__", "__SGCC_IBM_SLC__", "__IBM_386SLC__", "__IBM_486SLC2__", "__IBM_BLUE_LIGHTNING__",
              "__SGCC_CYRIX_EMMI__", "__MMX__", "__SSE__", "__3dNOW__", "__3dNOW_A__", "__athlon__", "__athlon_sse__", "__i686__",
              "__SSE2__", "__SSE3__", "__pentium4__", "__prescott__", "__VIA__", "__VIA_C3__", "__VIA_C7__",
              "__VIA_NANO__", "__VIA_PADLOCK__", "__VIA_PADLOCK_ACE2__", "__VIA_PADLOCK_PHE__", "__VIA_PADLOCK_PMM__",
              "__ZHAOXIN__", "__KAIXIAN__", "__SGCC_ZHAOXIN_GMI__", "__ZHAOXIN_GMI__", "__ZHAOXIN_SM2__",
              "__ZHAOXIN_SM3__", "__ZHAOXIN_SM4__", "__SM3__", "__SM4__"]


# 複数の .c: 最初のファイルも読むこと、同じ名前の static が混ざらないこと、errno と signal の表が 1 つであること
def test_multi_source(sgcc, run_pe32, native_elf, td):
    print("=== 0. Several source files ===")
    src = {"s1.c": """
#include <stdio.h>
#include <errno.h>
#include <signal.h>
struct v { int v; int f; };
static int v = 1, w[3] = {4, 5, 6}, *pw = &w[1]; static int f(void);
static int (*fp)(void) = f; static const char *const nm[] = {"a1", "b1"};
int g(void); int h3(void); extern int shared; static int hit; static void on(int s) { hit = s; }
static int f(void) { static int n = 100; struct v q = {.v = 1, .f = 2}; puts(__func__); return n++ + v + q.f; }
int main(void) {
  struct v t = {3, 4}, *tp = &t;
  printf("%d %d %d\\n", v, t.v, tp->f); printf("%d\\n", *pw); printf("%d\\n", f()); printf("%d\\n", fp());
  signal(SIGTERM, on); errno = 0;
  printf("%s %d\\n", nm[1], g()); printf("%d %d %d %d\\n", h3(), shared, errno, hit == SIGTERM);
  return 0;
}
""", "s2.c": """
#include <stdio.h>
#include <errno.h>
#include <signal.h>
struct v { char b[9]; }; static int v = 2; int shared = 77;
static int f(void) { static int n = 200; return n + v; }
static int h(void) { return 1; }
static const char *const nm[] = {"a2", "b2"};
int g(void) { errno = 5; raise(SIGTERM); printf("%s\\n", nm[0]); return f() * 100 + (int)sizeof(struct v) + h(); }
""", "s3.c": "int h(void) { return 1000; }\nstatic int g(void) { return 3; }\nint h3(void) { return h() + g(); }\n"}
    for n, t in src.items():
        with open(os.path.join(td, n), "w") as fp:
            fp.write(t)
    want = "1 3 4\n5\nf\n103\nf\n104\na2\nb1 20210\n1003 77 5 1\n"
    files = [os.path.join(td, n) for n in src]
    for tgt, runner in (("i386", [] if native_elf else None), ("i386-pe", [run_pe32] if run_pe32 else None), ("i386-dos32", None)):
        for opt in ("-O0", "-Os"):
            out = os.path.join(td, "m." + tgt)
            r = run_cmd([sgcc, "--target=" + tgt, opt, *files, "-o", out])
            check(f"{tgt} {opt} three source files build", r.returncode == 0, r.stderr)
            if r.returncode == 0 and runner is not None:
                os.chmod(out, 0o755)
                r = run_cmd([*runner, out])
                check(f"{tgt} {opt} three source files run", r.stdout.replace("\r", "") == want, repr(r.stdout))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", default="build/sgcc")
    ap.add_argument("--run-pe32", default=None, help="Path to compiled run_pe32 binary")
    ap.add_argument("--part", choices=["all", "base", "vendor"], default="all",
                    help="base = sections 1-10, vendor = 11-17 (the two can run in parallel)")
    args = ap.parse_args()

    sgcc = os.path.abspath(args.sgcc)
    run_pe32 = os.path.abspath(args.run_pe32) if args.run_pe32 else None
    native_elf = can_run_i386_native()

    if args.part != "base":
        with tempfile.TemporaryDirectory(prefix="sgcc_i386v_") as td:
            test_vendor_cpus(sgcc, run_pe32, native_elf, td)
    if args.part == "vendor":
        print(f"\n=== Summary: {PASSED} passed, {FAILED} failed ===")
        return 0 if FAILED == 0 else 1

    with tempfile.TemporaryDirectory(prefix="sgcc_i386m_") as td:
        test_multi_source(sgcc, run_pe32, native_elf, td)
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

        # ------------------------------------------------------------------
        # 9. Intel P6 Family: Pentium Pro (i686), Pentium II, Pentium III + SSE
        # ------------------------------------------------------------------
        print("=== 9. Intel P6: Pentium Pro (i686), Pentium II, Pentium III + SSE ===")
        r = run_cmd([sgcc, "--list-targets"])
        check("list-targets includes i686*, pentium2*, pentium3*",
              r.returncode == 0 and "i686" in r.stdout and "i686-pe" in r.stdout
              and "i686-dos32" in r.stdout and "pentium2" in r.stdout
              and "pentium2-pe" in r.stdout and "pentium2-dos32" in r.stdout
              and "pentium3" in r.stdout and "pentium3-pe" in r.stdout
              and "pentium3-dos32" in r.stdout,
              r.stdout + r.stderr)

        mp6_src = (
            "#ifdef __SGCC_CPU_686__\nint c686 = 1;\n#endif\n"
            "#ifdef __i686__\nint gi686 = 1;\n#endif\n"
            "#ifdef __pentiumpro__\nint gppro = 1;\n#endif\n"
            "#ifdef __pentium2__\nint gp2 = 1;\n#endif\n"
            "#ifdef __pentium3__\nint gp3 = 1;\n#endif\n"
            "#ifdef __SGCC_FPU_686__\nint f686 = 1;\n#endif\n"
            "#ifdef __MMX__\nint gmmx = 1;\n#endif\n"
            "#ifdef __SSE__\nint gsse = 1;\n#endif\n"
        )
        p_mp6 = os.path.join(td, "mp6.c")
        with open(p_mp6, "w") as fp:
            fp.write(mp6_src)
        r = run_cmd([sgcc, "--target=i686", "-E", p_mp6])
        check("i686 macros (__SGCC_CPU_686__ + __i686__ + __pentiumpro__, no MMX/SSE)",
              r.returncode == 0 and "int c686 = 1;" in r.stdout and "int gi686 = 1;" in r.stdout
              and "int gppro = 1;" in r.stdout and "int f686 = 1;" in r.stdout
              and "int gmmx = 1;" not in r.stdout and "int gsse = 1;" not in r.stdout,
              r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=pentium2", "-E", p_mp6])
        check("pentium2 macros (__SGCC_CPU_686__ + __pentium2__ + __MMX__, no SSE)",
              r.returncode == 0 and "int c686 = 1;" in r.stdout and "int gp2 = 1;" in r.stdout
              and "int gmmx = 1;" in r.stdout and "int gsse = 1;" not in r.stdout,
              r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=pentium3", "-E", p_mp6])
        check("pentium3 macros (__SGCC_CPU_686__ + __pentium3__ + __MMX__ + __SSE__)",
              r.returncode == 0 and "int c686 = 1;" in r.stdout and "int gp3 = 1;" in r.stdout
              and "int gmmx = 1;" in r.stdout and "int gsse = 1;" in r.stdout,
              r.stdout + r.stderr)

        # 9a. Pentium Pro (i686): branchless CMOVNE + direct-EFLAGS FUCOMIP
        p6_src = r"""
#include <stdio.h>
#include <math.h>

static int min_cmov(int a, int b) {
    return a < b ? a : b;
}

static int safe_deref(const int *p) {
    // Must stay branched (NOT cmov!) so p == NULL never traps
    return p ? *p : -99;
}

static int fcmp_test(double x, double y) {
    int r = 0;
    if (x < y)  r |= 1;
    if (x <= y) r |= 2;
    if (x == y) r |= 4;
    if (x != y) r |= 8;
    if (x > y)  r |= 16;
    if (x >= y) r |= 32;
    return r;
}

int main(void) {
    int m1 = min_cmov(42, 17);
    int m2 = min_cmov(-5, 10);
    if (m1 != 17 || m2 != -5) return 1;

    int val = 77;
    if (safe_deref((const int *)0) != -99) return 2;
    if (safe_deref(&val) != 77) return 3;

    // FUCOMIP FP comparisons: normal + equal + NaN
    if (fcmp_test(1.5, 2.5) != (1 | 2 | 8)) return 4;
    if (fcmp_test(2.5, 2.5) != (2 | 4 | 32)) return 5;
    if (fcmp_test(3.5, 2.5) != (8 | 16 | 32)) return 6;
    double zero = 0.0;
    double nanv = zero / zero;
    if (fcmp_test(nanv, 1.0) != 8) return 7; // only != is true for NaN
    if (fcmp_test(nanv, nanv) != 8) return 8;
    if ((_Bool)0.0 != 0 || (_Bool)2.25 != 1) return 9;

    double s = sqrt(81.0);
    if (s != 9.0) return 10;
    printf("P6_OK min=%d,%d deref=%d s=%.1f\n", m1, m2, safe_deref(&val), s);
    return 0;
}
"""
        elf_p6 = os.path.join(td, "p6.elf")
        r = compile_c(sgcc, p6_src, elf_p6, target="i686", cwd=td, filename="p6.c")
        check("compile ELF32 --target=i686 (Pentium Pro)", r.returncode == 0, r.stderr)
        rdp6 = run_cmd([sgcc, "--disasm", elf_p6])
        check("disasm i686 emits cmovne and fucomip (no fnstsw in FP cmp)",
              rdp6.returncode == 0 and "cmovne eax, ecx" in rdp6.stdout
              and "fucomip st(0), st(1)" in rdp6.stdout and "fnstsw ax" not in rdp6.stdout,
              rdp6.stderr or rdp6.stdout[:500])
        if native_elf:
            rr = run_cmd([elf_p6])
            check("native exec ELF32 --target=i686 (CMOVNE + FUCOMIP + NaN)",
                  rr.returncode == 0 and "P6_OK min=17,-5 deref=77 s=9.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # Verify <mmintrin.h> and <xmmintrin.h> are rejected on plain i686 (Pentium Pro)
        r_p6_mmx = compile_c(sgcc, "#include <mmintrin.h>\nint main(void){return 0;}\n",
                             os.path.join(td, "p6_nommx.elf"), target="i686", cwd=td, filename="p6nommx.c")
        check("<mmintrin.h> rejected on i686 (Pentium Pro has no MMX)",
              r_p6_mmx.returncode != 0, "expected error")
        r_p6_sse = compile_c(sgcc, "#include <xmmintrin.h>\nint main(void){return 0;}\n",
                             os.path.join(td, "p6_nosse.elf"), target="i686", cwd=td, filename="p6nosse.c")
        check("<xmmintrin.h> rejected on i686 (Pentium Pro has no SSE)",
              r_p6_sse.returncode != 0, "expected error")

        # Win32 PE32 --target=i686-pe & DOS32 LE --target=i686-dos32 (cpu_type == 5)
        pe_p6 = os.path.join(td, "p6_pe.exe")
        r = compile_c(sgcc, p6_src, pe_p6, target="i686-pe", cwd=td, filename="p6.c")
        check("compile Win32 PE32 --target=i686-pe", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, "--reloc", pe_p6])
            check("run Win32 PE32 --target=i686-pe (--reloc + CMOVNE + FUCOMIP)",
                  rr.returncode == 0 and "P6_OK min=17,-5 deref=77 s=9.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        le_p6 = os.path.join(td, "p6_le.exe")
        r = compile_c(sgcc, p6_src, le_p6, target="i686-dos32", cwd=td, filename="p6.c")
        check("compile DOS32 LE --target=i686-dos32", r.returncode == 0, r.stderr)
        with open(le_p6, "rb") as fp:
            l6b = fp.read()
        l6off = struct.unpack_from("<I", l6b, 60)[0]
        l6cpu = struct.unpack_from("<H", l6b, l6off + 8)[0]
        check("DOS32 LE header cpu_type == 5 (P6/686)", l6cpu == 5, f"cpu={l6cpu}")
        rd_l6 = run_cmd([sgcc, "--disasm", le_p6])
        check("disasm DOS32 LE i686 shows CPU=P6/686(5), cmovne, fucomip",
              rd_l6.returncode == 0 and "CPU=P6/686(5)" in rd_l6.stdout
              and "cmovne eax, ecx" in rd_l6.stdout and "fucomip st(0), st(1)" in rd_l6.stdout,
              rd_l6.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, le_p6])
            check("run DOS32 LE --target=i686-dos32 (Pentium Pro)",
                  rr.returncode == 0 and "P6_OK min=17,-5 deref=77 s=9.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # 9b. Pentium II (P6 + MMX, no SSE)
        p2_src = r"""
#include <stdio.h>
#include <mmintrin.h>

static int max_i(int a, int b) { return a > b ? a : b; }

int main(void) {
    __m64 a = _mm_set_pi16(10, 20, 30, 40);
    __m64 b = _mm_set_pi16(1, 2, 3, 4);
    __m64 r = _mm_madd_pi16(a, b);
    int d[2];
    *(__m64 *)d = r;
    _mm_empty();
    int m = max_i(d[0], d[1]);
    if (d[0] != 250 || d[1] != 50 || m != 250) return 1;
    if (!(2.5 > 1.25)) return 2;
    printf("P2_OK d=%d,%d max=%d\n", d[0], d[1], m);
    return 0;
}
"""
        elf_p2 = os.path.join(td, "p2.elf")
        r = compile_c(sgcc, p2_src, elf_p2, target="pentium2", cwd=td, filename="p2.c")
        check("compile ELF32 --target=pentium2 (P6 + MMX)", r.returncode == 0, r.stderr)
        rdp2 = run_cmd([sgcc, "--disasm", elf_p2])
        check("disasm pentium2 emits cmovne, fucomip, pmaddwd, emms",
              rdp2.returncode == 0 and "cmovne eax, ecx" in rdp2.stdout
              and "fucomip st(0), st(1)" in rdp2.stdout
              and "pmaddwd mm0" in rdp2.stdout and "emms" in rdp2.stdout,
              rdp2.stderr)
        if native_elf:
            rr = run_cmd([elf_p2])
            check("native exec ELF32 --target=pentium2",
                  rr.returncode == 0 and "P2_OK d=250,50 max=250" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")
        r_p2_sse = compile_c(sgcc, "#include <xmmintrin.h>\nint main(void){return 0;}\n",
                             os.path.join(td, "p2_nosse.elf"), target="pentium2", cwd=td, filename="p2nosse.c")
        check("<xmmintrin.h> rejected on pentium2 (no SSE)", r_p2_sse.returncode != 0, "expected error")
        pe_p2 = os.path.join(td, "p2_pe.exe")
        r = compile_c(sgcc, p2_src, pe_p2, target="pentium2-pe", cwd=td, filename="p2.c")
        check("compile Win32 PE32 --target=pentium2-pe", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, "--reloc", pe_p2])
            check("run Win32 PE32 --target=pentium2-pe (--reloc)",
                  rr.returncode == 0 and "P2_OK d=250,50 max=250" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # 9c. Pentium III (P6 + MMX + SSE1 <xmmintrin.h>)
        p3_src = r"""
#include <stdio.h>
#include <math.h>
#include <xmmintrin.h>

static int choose_p3(int c, int a, int b) { return c ? a : b; }

int main(void) {
    // 1. Packed 4xfloat arithmetic: add, sub, mul, div, sqrt, min, max
    __m128 a = _mm_set_ps(16.0f, 9.0f, 4.0f, 1.0f);
    __m128 b = _mm_set_ps(2.0f, 3.0f, 2.0f, 1.0f);
    float out[4];

    _mm_storeu_ps(out, _mm_add_ps(a, b));
    if (out[0] != 2.0f || out[1] != 6.0f || out[2] != 12.0f || out[3] != 18.0f) return 1;

    _mm_storeu_ps(out, _mm_sub_ps(a, b));
    if (out[0] != 0.0f || out[1] != 2.0f || out[2] != 6.0f || out[3] != 14.0f) return 2;

    _mm_storeu_ps(out, _mm_mul_ps(a, b));
    if (out[0] != 1.0f || out[1] != 8.0f || out[2] != 27.0f || out[3] != 32.0f) return 3;

    _mm_storeu_ps(out, _mm_div_ps(a, b));
    if (out[0] != 1.0f || out[1] != 2.0f || out[2] != 3.0f || out[3] != 8.0f) return 4;

    _mm_storeu_ps(out, _mm_sqrt_ps(a));
    if (out[0] != 1.0f || out[1] != 2.0f || out[2] != 3.0f || out[3] != 4.0f) return 5;

    _mm_storeu_ps(out, _mm_min_ps(_mm_set_ps(1.0f, 5.0f, 2.0f, 9.0f), _mm_set_ps(4.0f, 3.0f, 6.0f, 7.0f)));
    if (out[0] != 7.0f || out[1] != 2.0f || out[2] != 3.0f || out[3] != 1.0f) return 6;

    _mm_storeu_ps(out, _mm_max_ps(_mm_set_ps(1.0f, 5.0f, 2.0f, 9.0f), _mm_set_ps(4.0f, 3.0f, 6.0f, 7.0f)));
    if (out[0] != 9.0f || out[1] != 6.0f || out[2] != 5.0f || out[3] != 4.0f) return 7;

    // Approximate rcp & rsqrt (12-bit precision -> within 0.01)
    _mm_storeu_ps(out, _mm_rcp_ps(_mm_set1_ps(4.0f)));
    if (out[0] < 0.24f || out[0] > 0.26f) return 8;
    _mm_storeu_ps(out, _mm_rsqrt_ps(_mm_set1_ps(16.0f)));
    if (out[0] < 0.24f || out[0] > 0.26f) return 9;

    // 2. Shuffle, unpack, bitwise, compare + movemask
    __m128 rev = _mm_shuffle_ps(a, a, _MM_SHUFFLE(0, 1, 2, 3));
    _mm_storeu_ps(out, rev);
    if (out[0] != 16.0f || out[1] != 9.0f || out[2] != 4.0f || out[3] != 1.0f) return 10;

    __m128 ulo = _mm_unpacklo_ps(_mm_set_ps(4.0f, 3.0f, 2.0f, 1.0f), _mm_set_ps(40.0f, 30.0f, 20.0f, 10.0f));
    _mm_storeu_ps(out, ulo);
    if (out[0] != 1.0f || out[1] != 10.0f || out[2] != 2.0f || out[3] != 20.0f) return 11;

    // a=[1,4,9,16] < [2,2,10,10] -> lanes 0 & 2 true -> mask 0b0101 = 5
    int mask = _mm_movemask_ps(_mm_cmplt_ps(a, _mm_set_ps(10.0f, 10.0f, 2.0f, 2.0f)));
    if (mask != 5) return 12;

    __m128 xo = _mm_xor_ps(a, a);
    _mm_storeu_ps(out, _mm_or_ps(xo, _mm_and_ps(b, b)));
    if (out[0] != 1.0f || out[3] != 2.0f) return 13;

    // 3. Scalar SSE: add_ss, sqrt_ss, comilt_ss, comieq_ss, cvttss_si32
    __m128 sc = _mm_add_ss(_mm_set_ps(9.0f, 8.0f, 7.0f, 3.5f), _mm_set_ss(4.25f));
    _mm_storeu_ps(out, sc);
    if (out[0] != 7.75f || out[1] != 7.0f || out[2] != 8.0f || out[3] != 9.0f) return 14;
    if (_mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(36.0f))) != 6.0f) return 15;
    if (_mm_comilt_ss(_mm_set_ss(2.0f), _mm_set_ss(5.0f)) != 1) return 16;
    if (_mm_comilt_ss(_mm_set_ss(5.0f), _mm_set_ss(2.0f)) != 0) return 17;
    if (_mm_comieq_ss(_mm_set_ss(3.0f), _mm_set_ss(3.0f)) != 1) return 18;
    if (_mm_cvttss_si32(_mm_set_ss(42.9f)) != 42) return 19;

    // 4. SSE-MMX integer extensions + prefetch + sfence + EMMS + x87 FPU
    _mm_prefetch((const char *)out, _MM_HINT_T0);
    _mm_sfence();

    unsigned char ub[8];
    __m64 u1 = _mm_set_pi8(10, 20, 30, 40, 50, 60, 70, 80);
    __m64 u2 = _mm_set_pi8(20, 10, 40, 30, 60, 50, 80, 70);
    *(__m64 *)ub = _mm_avg_pu8(u1, u2);
    if (ub[0] != 75 || ub[7] != 15) return 20;
    *(__m64 *)ub = _mm_max_pu8(u1, u2);
    if (ub[0] != 80 || ub[1] != 80) return 21;
    *(__m64 *)ub = _mm_min_pu8(u1, u2);
    if (ub[0] != 70 || ub[7] != 10) return 22;

    short sw[4];
    *(__m64 *)sw = _mm_max_pi16(_mm_set_pi16(-5, 10, 300, -100), _mm_set_pi16(-10, 20, 100, 0));
    if (sw[0] != 0 || sw[1] != 300 || sw[2] != 20 || sw[3] != -5) return 23;
    *(__m64 *)sw = _mm_min_pi16(_mm_set_pi16(-5, 10, 300, -100), _mm_set_pi16(-10, 20, 100, 0));
    if (sw[0] != -100 || sw[1] != 100 || sw[2] != 10 || sw[3] != -10) return 24;

    // PSADBW: sum of |u1[i] - u2[i]| = 8 * 10 = 80
    int sad = _mm_cvtsi64_si32(_mm_sad_pu8(u1, u2));
    if (sad != 80) return 25;

    // PSHUFW: reverse 4x16-bit words
    *(__m64 *)sw = _mm_shuffle_pi16(_mm_set_pi16(40, 30, 20, 10), _MM_SHUFFLE(0, 1, 2, 3));
    if (sw[0] != 40 || sw[1] != 30 || sw[2] != 20 || sw[3] != 10) return 26;

    // PMOVMSKB: high bit of each byte -> 0b10100101 = 0xA5
    int bmask = _mm_movemask_pi8(_mm_set_pi8((char)0x80, 1, (char)0xFF, 2, 3, (char)0x90, 4, (char)0x81));
    if (bmask != 0xA5) return 27;

    _mm_empty();
    double fv = sqrt(16.0) + cos(0.0); // 4.0 + 1.0 = 5.0
    if (fv != 5.0 || !(fv > 4.5)) return 28;
    if (choose_p3(1, 123, 456) != 123) return 29;

    printf("P3_SSE_OK mask=%d sad=%d bmask=%x fv=%.1f\n", mask, sad, bmask, fv);
    return 0;
}
"""
        elf_p3 = os.path.join(td, "p3.elf")
        r = compile_c(sgcc, p3_src, elf_p3, target="pentium3", cwd=td, filename="p3.c")
        check("compile ELF32 --target=pentium3 (SSE1 + SSE-MMX + P6)", r.returncode == 0, r.stderr)
        rdp3 = run_cmd([sgcc, "--disasm", elf_p3])
        check("disasm pentium3 emits SSE1, SSE-MMX, CMOVNE, FUCOMIP, EMMS",
              rdp3.returncode == 0
              and "movups" in rdp3.stdout and "addps" in rdp3.stdout
              and "mulps" in rdp3.stdout and "sqrtps" in rdp3.stdout
              and "shufps" in rdp3.stdout and "cmpps" in rdp3.stdout
              and "movmskps" in rdp3.stdout and "addss" in rdp3.stdout
              and "sqrtss" in rdp3.stdout and "comiss" in rdp3.stdout
              and "cvttss2si" in rdp3.stdout and "pavgb" in rdp3.stdout
              and "psadbw" in rdp3.stdout and "pshufw" in rdp3.stdout
              and "pmovmskb" in rdp3.stdout and "sfence" in rdp3.stdout
              and "prefetcht0" in rdp3.stdout and "cmovne eax, ecx" in rdp3.stdout
              and "fucomip st(0), st(1)" in rdp3.stdout and "emms" in rdp3.stdout,
              rdp3.stderr or rdp3.stdout[:600])
        if native_elf:
            rr = run_cmd([elf_p3])
            check("native exec ELF32 --target=pentium3 (SSE1 + SSE-MMX + EMMS + FPU)",
                  rr.returncode == 0 and "P3_SSE_OK mask=5 sad=80 bmask=a5 fv=5.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # Multi-file -c link with --target=pentium3 (e_flags auto-detect)
        op3_1 = os.path.join(td, "p3a.o")
        op3_2 = os.path.join(td, "p3b.o")
        r1 = compile_c(sgcc, "extern float sse_dot4(const float *a, const float *b);\n#include <stdio.h>\nint main(void){ float a[4]={1,2,3,4}, b[4]={10,20,30,40}; float d=sse_dot4(a,b); printf(\"LP3=%.1f\\n\", d); return d==300.0f ? 0 : 1; }\n",
                       op3_1, target="pentium3", extra=["-c"], cwd=td, filename="p3a.c")
        r2 = compile_c(sgcc, "#include <xmmintrin.h>\nfloat sse_dot4(const float *a, const float *b){ __m128 p=_mm_mul_ps(_mm_loadu_ps(a), _mm_loadu_ps(b)); float t[4]; _mm_storeu_ps(t, p); return t[0]+t[1]+t[2]+t[3]; }\n",
                       op3_2, target="pentium3", extra=["-c"], cwd=td, filename="p3b.c")
        lnk_p3 = os.path.join(td, "lnk_p3.elf")
        rl = run_cmd([sgcc, "-o", lnk_p3, op3_1, op3_2])
        check("compile & link multi-file pentium3 ELF32 .o",
              r1.returncode == 0 and r2.returncode == 0 and rl.returncode == 0,
              r1.stderr + r2.stderr + rl.stderr)
        if native_elf:
            rr = run_cmd([lnk_p3])
            check("native exec linked pentium3 ELF32",
                  rr.returncode == 0 and "LP3=300.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # Win32 PE32 --target=pentium3-pe
        pe_p3 = os.path.join(td, "p3_pe.exe")
        r = compile_c(sgcc, p3_src, pe_p3, target="pentium3-pe", cwd=td, filename="p3.c")
        check("compile Win32 PE32 --target=pentium3-pe", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, "--reloc", pe_p3])
            check("run Win32 PE32 --target=pentium3-pe (--reloc + SSE1 + SSE-MMX)",
                  rr.returncode == 0 and "P3_SSE_OK mask=5 sad=80 bmask=a5 fv=5.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # DOS32 LE --target=pentium3-dos32 (cpu_type == 5)
        le_p3 = os.path.join(td, "p3_le.exe")
        r = compile_c(sgcc, p3_src, le_p3, target="pentium3-dos32", cwd=td, filename="p3.c")
        check("compile DOS32 LE --target=pentium3-dos32", r.returncode == 0, r.stderr)
        with open(le_p3, "rb") as fp:
            l7b = fp.read()
        l7off = struct.unpack_from("<I", l7b, 60)[0]
        l7cpu = struct.unpack_from("<H", l7b, l7off + 8)[0]
        check("DOS32 LE header cpu_type == 5 (P6/686)", l7cpu == 5, f"cpu={l7cpu}")
        if run_pe32:
            rr = run_cmd([run_pe32, le_p3])
            check("run DOS32 LE --target=pentium3-dos32 (Pentium III SSE1 + SSE-MMX)",
                  rr.returncode == 0 and "P3_SSE_OK mask=5 sad=80 bmask=a5 fv=5.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # ------------------------------------------------------------------
        # 10. AMD K6-2 / K6-2+ / K6-III (P5 + MMX + 3DNow! & 3DNow!+)
        # ------------------------------------------------------------------
        print("=== 10. AMD K6-2 / K6-2+ / K6-III (3DNow! & 3DNow!+) ===")
        r = run_cmd([sgcc, "--list-targets"])
        check("list-targets includes k6-2*, k6-2+*, k6-3*",
              r.returncode == 0 and "k6-2" in r.stdout and "k6-2-pe" in r.stdout
              and "k6-2-dos32" in r.stdout and "k6-2+" in r.stdout
              and "k6-2+-pe" in r.stdout and "k6-2+-dos32" in r.stdout
              and "k6-3" in r.stdout and "k6-3-pe" in r.stdout
              and "k6-3-dos32" in r.stdout,
              r.stdout + r.stderr)

        mk6_src = (
            "#ifdef __SGCC_CPU_586__\nint c586 = 1;\n#endif\n"
            "#ifdef __i686__\nint gi686 = 1;\n#endif\n"
            "#ifdef __k6__\nint gk6 = 1;\n#endif\n"
            "#ifdef __k6_2__\nint gk62 = 1;\n#endif\n"
            "#ifdef __k6_2_plus__\nint gk62p = 1;\n#endif\n"
            "#ifdef __k6_3__\nint gk63 = 1;\n#endif\n"
            "#ifdef __k6_3_plus__\nint gk63p = 1;\n#endif\n"
            "#ifdef __MMX__\nint gmmx = 1;\n#endif\n"
            "#ifdef __3dNOW__\nint g3dn = 1;\n#endif\n"
            "#ifdef __3dNOW_A__\nint g3dna = 1;\n#endif\n"
            "#ifdef __SSE__\nint gsse = 1;\n#endif\n"
        )
        p_mk6 = os.path.join(td, "mk6.c")
        with open(p_mk6, "w") as fp:
            fp.write(mk6_src)
        r = run_cmd([sgcc, "--target=k6-2", "-E", p_mk6])
        check("k6-2 macros (586 + __k6__ + __k6_2__ + __MMX__ + __3dNOW__, no 3dNOW_A/i686/SSE)",
              r.returncode == 0 and "int c586 = 1;" in r.stdout and "int gk6 = 1;" in r.stdout
              and "int gk62 = 1;" in r.stdout and "int gmmx = 1;" in r.stdout
              and "int g3dn = 1;" in r.stdout and "int g3dna = 1;" not in r.stdout
              and "int gi686 = 1;" not in r.stdout and "int gsse = 1;" not in r.stdout,
              r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=k6-2+", "-E", p_mk6])
        check("k6-2+ macros (+ __k6_2_plus__ + __3dNOW_A__)",
              r.returncode == 0 and "int gk62p = 1;" in r.stdout and "int g3dna = 1;" in r.stdout
              and "int gi686 = 1;" not in r.stdout, r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=k6-3", "-E", p_mk6])
        check("k6-3 macros (__k6_3__ + __3dNOW__, no __3dNOW_A__)",
              r.returncode == 0 and "int gk63 = 1;" in r.stdout and "int g3dn = 1;" in r.stdout
              and "int g3dna = 1;" not in r.stdout, r.stdout + r.stderr)
        r = run_cmd([sgcc, "--target=k6-3", "--cpu=k6-3+", "-E", p_mk6])
        check("k6-3 --cpu=k6-3+ macros (+ __k6_3_plus__ + __3dNOW_A__)",
              r.returncode == 0 and "int gk63 = 1;" in r.stdout and "int gk63p = 1;" in r.stdout
              and "int g3dna = 1;" in r.stdout, r.stdout + r.stderr)

        # Negative guards: <mm3dnow.h> rejected on Pentium MMX & Pentium III; <xmmintrin.h> rejected on K6
        r_no3d = compile_c(sgcc, "#include <mm3dnow.h>\nint main(void){return 0;}\n",
                           os.path.join(td, "no3d.elf"), target="pentium-mmx", cwd=td, filename="no3d.c")
        check("<mm3dnow.h> rejected on pentium-mmx", r_no3d.returncode != 0, "expected error")
        r_k6sse = compile_c(sgcc, "#include <xmmintrin.h>\nint main(void){return 0;}\n",
                            os.path.join(td, "k6sse.elf"), target="k6-3", cwd=td, filename="k6sse.c")
        check("<xmmintrin.h> rejected on k6-3", r_k6sse.returncode != 0, "expected error")
        r_k6ext = compile_c(sgcc, "#include <mm3dnow.h>\nint main(void){ __m64 a=_m_from_float(1.0f); __m64 b=_m_pswapd(a); _m_femms(); return (int)_m_to_float(b); }\n",
                            os.path.join(td, "k6noext.elf"), target="k6-2", cwd=td, filename="k6noext.c")
        check("3DNow!+ (_m_pswapd) rejected on plain k6-2", r_k6ext.returncode != 0, "expected error")

        # 10a. K6-2 P5 purity (NO P6 CMOV/FUCOMIP!) + native MMX/x87 ELF32 exec
        k6_pure_src = r"""
#include <stdio.h>
#include <mmintrin.h>
static int min_p5(int a, int b) { return a < b ? a : b; }
int main(void) {
    int m = min_p5(30, 12);
    int cmp = (2.5 > 1.25) ? 1 : 0;
    __m64 r = _mm_add_pi16(_mm_set_pi16(1,2,3,4), _mm_set_pi16(10,20,30,40));
    short s[4]; *(__m64 *)s = r; _mm_empty();
    printf("K6_P5_OK m=%d cmp=%d s0=%d\n", m, cmp, (int)s[0]);
    return (m == 12 && cmp == 1 && s[0] == 44) ? 0 : 1;
}
"""
        elf_k6p5 = os.path.join(td, "k6_p5.elf")
        r = compile_c(sgcc, k6_pure_src, elf_k6p5, target="k6-2", cwd=td, filename="k6_p5.c")
        check("compile ELF32 --target=k6-2 (P5+MMX purity)", r.returncode == 0, r.stderr)
        rdk6p5 = run_cmd([sgcc, "--disasm", elf_k6p5])
        check("disasm k6-2 avoids P6 cmov/fucomip (real K6-2 hardware safe)",
              rdk6p5.returncode == 0 and "cmov" not in rdk6p5.stdout
              and "fucomip" not in rdk6p5.stdout and "fucompp" in rdk6p5.stdout,
              rdk6p5.stderr)
        if native_elf:
            rr = run_cmd([elf_k6p5])
            check("native exec ELF32 --target=k6-2 (P5+MMX+FPU)",
                  rr.returncode == 0 and "K6_P5_OK m=12 cmp=1 s0=44" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        # 10b. Core 3DNow! (all 21 instructions + FEMMS + PREFETCH/W + x87 after FEMMS)
        k62_src = r"""
#include <stdio.h>
#include <math.h>
#include <mm3dnow.h>

static int feq2(__m64 v, float e0, float e1) {
    float f[2];
    *(__m64 *)f = v;
    _m_femms();
    return (f[0] == e0 && f[1] == e1);
}

int main(void) {
    float buf[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    _m_prefetch(buf);
    _m_prefetchw(buf);

    __m64 a = _m_from_float2(10.0f, 4.0f);  // [4.0, 10.0]
    __m64 b = _m_from_float2(2.0f,  5.0f);  // [5.0,  2.0]
    int   iv[2];
    unsigned int uv[2];

    if (!feq2(_m_pfadd(a, b), 9.0f, 12.0f)) return 1;
    if (!feq2(_m_pfsub(a, b), -1.0f, 8.0f)) return 2;
    if (!feq2(_m_pfsubr(a, b), 1.0f, -8.0f)) return 3;
    if (!feq2(_m_pfmul(a, b), 20.0f, 20.0f)) return 4;
    // PFACC: [a0+a1, b0+b1] = [14.0, 7.0]
    if (!feq2(_m_pfacc(a, b), 14.0f, 7.0f)) return 5;
    if (!feq2(_m_pfmin(a, b), 4.0f, 2.0f)) return 6;
    if (!feq2(_m_pfmax(a, b), 5.0f, 10.0f)) return 7;

    *(__m64 *)uv = _m_pfcmpeq(_m_from_float2(3.0f, 4.0f), _m_from_float2(9.0f, 4.0f));
    if (uv[0] != 0xFFFFFFFFu || uv[1] != 0u) return 8;
    *(__m64 *)uv = _m_pfcmpge(a, b); // [4>=5 (0), 10>=2 (1)]
    if (uv[0] != 0u || uv[1] != 0xFFFFFFFFu) return 9;
    *(__m64 *)uv = _m_pfcmpgt(b, a); // [5>4 (1), 2>10 (0)]
    if (uv[0] != 0xFFFFFFFFu || uv[1] != 0u) return 10;

    // PF2ID & PI2FD
    _m_femms();
    __m64 c_f = _m_from_float2(-7.9f, 42.6f);
    *(__m64 *)iv = _m_pf2id(c_f);
    _m_femms();
    if (iv[0] != 42 || iv[1] != -7) return 11;
    if (!feq2(_m_pi2fd(_mm_set_pi32(-12, 34)), 34.0f, -12.0f)) return 12;

    // Newton-Raphson reciprocal: 1 / 4.0 = 0.25
    __m64 x = _m_from_float(4.0f);
    __m64 r0 = _m_pfrcp(x);
    __m64 r1 = _m_pfrcpit1(x, r0);
    __m64 r2 = _m_pfrcpit2(r1, r0);
    _m_femms();
    float inv4 = _m_to_float(r2);
    if (inv4 < 0.249f || inv4 > 0.251f) return 13;

    // Newton-Raphson rsqrt: 1 / sqrt(16.0) = 0.25
    __m64 y = _m_from_float(16.0f);
    __m64 s0 = _m_pfrsqrt(y);
    __m64 s1 = _m_pfrsqit1(_m_pfmul(s0, s0), y);
    __m64 s2 = _m_pfrcpit2(s1, s0);
    _m_femms();
    float rsq16 = _m_to_float(s2);
    if (rsq16 < 0.249f || rsq16 > 0.251f) return 14;

    // PMULHRW: (16384 * 16384 + 32768) >> 16 = 4096
    short hw[4];
    *(__m64 *)hw = _m_pmulhrw(_mm_set_pi16(16384, -16384, 32767, 0), _mm_set_pi16(16384, 16384, 2, 0));
    if (hw[3] != 4096 || hw[2] != -4096 || hw[1] != 1 || hw[0] != 0) return 15;

    // PAVGUSB: (100 + 201 + 1) >> 1 = 151
    unsigned char ub[8];
    *(__m64 *)ub = _m_pavgusb(_mm_set_pi8(0,0,0,0, 10, 20, 100, (char)200),
                              _mm_set_pi8(0,0,0,0, 20, 31, (char)201, (char)250));
    if (ub[0] != 225 || ub[1] != 151 || ub[2] != 26 || ub[3] != 15) return 16;

    // FEMMS switches cleanly back to x87 FPU
    _m_femms();
    double fv = sqrt(64.0) + cos(0.0); // 8.0 + 1.0 = 9.0
    if (fv != 9.0) return 17;

    printf("K62_3DNOW_OK inv=%.2f rsq=%.2f hw=%d fv=%.1f\n", inv4, rsq16, (int)hw[3], fv);
    return 0;
}
"""
        elf_k62 = os.path.join(td, "k62.elf")
        r = compile_c(sgcc, k62_src, elf_k62, target="k6-2", cwd=td, filename="k62.c")
        check("compile ELF32 --target=k6-2 (full 3DNow!)", r.returncode == 0, r.stderr)
        rdk62 = run_cmd([sgcc, "--disasm", elf_k62])
        check("disasm k6-2 emits all 3DNow! opcodes + femms + prefetch/w (no cmov/fucomip)",
              rdk62.returncode == 0
              and "pfadd" in rdk62.stdout and "pfsub " in rdk62.stdout
              and "pfsubr" in rdk62.stdout and "pfmul" in rdk62.stdout
              and "pfacc" in rdk62.stdout and "pfmin" in rdk62.stdout
              and "pfmax" in rdk62.stdout and "pfcmpeq" in rdk62.stdout
              and "pfcmpge" in rdk62.stdout and "pfcmpgt" in rdk62.stdout
              and "pf2id" in rdk62.stdout and "pi2fd" in rdk62.stdout
              and "pfrcp " in rdk62.stdout and "pfrcpit1" in rdk62.stdout
              and "pfrcpit2" in rdk62.stdout and "pfrsqrt" in rdk62.stdout
              and "pfrsqit1" in rdk62.stdout and "pmulhrw" in rdk62.stdout
              and "pavgusb" in rdk62.stdout and "prefetch " in rdk62.stdout
              and "prefetchw" in rdk62.stdout and "femms" in rdk62.stdout
              and "cmov" not in rdk62.stdout and "fucomip" not in rdk62.stdout,
              rdk62.stderr or rdk62.stdout[:600])

        pe_k62 = os.path.join(td, "k62_pe.exe")
        r = compile_c(sgcc, k62_src, pe_k62, target="k6-2-pe", cwd=td, filename="k62.c")
        check("compile Win32 PE32 --target=k6-2-pe", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, "--reloc", pe_k62])
            check("run Win32 PE32 --target=k6-2-pe (--reloc + full 3DNow! + FEMMS + FPU)",
                  rr.returncode == 0 and "K62_3DNOW_OK inv=0.25 rsq=0.25 hw=4096 fv=9.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        le_k62 = os.path.join(td, "k62_le.exe")
        r = compile_c(sgcc, k62_src, le_k62, target="k6-2-dos32", cwd=td, filename="k62.c")
        check("compile DOS32 LE --target=k6-2-dos32", r.returncode == 0, r.stderr)
        with open(le_k62, "rb") as fp:
            lk2 = fp.read()
        lk2_off = struct.unpack_from("<I", lk2, 60)[0]
        lk2_cpu = struct.unpack_from("<H", lk2, lk2_off + 8)[0]
        check("DOS32 LE header cpu_type == 4 (P5/K6 class)", lk2_cpu == 4, f"cpu={lk2_cpu}")
        if run_pe32:
            rr = run_cmd([run_pe32, le_k62])
            check("run DOS32 LE --target=k6-2-dos32 (full 3DNow! + FEMMS + FPU)",
                  rr.returncode == 0 and "K62_3DNOW_OK inv=0.25 rsq=0.25 hw=4096 fv=9.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # 10c. AMD K6-2+ & K6-III+ Enhanced 3DNow!+ (PF2IW, PI2FW, PFNACC, PFPNACC, PSWAPD)
        k62p_src = r"""
#include <stdio.h>
#include <math.h>
#include <mm3dnow.h>

static int feq2(__m64 v, float e0, float e1) {
    float f[2];
    *(__m64 *)f = v;
    _m_femms();
    return (f[0] == e0 && f[1] == e1);
}

int main(void) {
    float f[2];
    int iv[2];

    // PSWAPD: swap [3.0, 7.0] -> [7.0, 3.0]
    __m64 a = _m_from_float2(7.0f, 3.0f);
    __m64 b = _m_from_float2(2.0f, 10.0f);
    if (!feq2(_m_pswapd(a), 7.0f, 3.0f)) return 1;

    // PFNACC: [a0-a1, b0-b1] = [3-7=-4, 10-2=8]
    if (!feq2(_m_pfnacc(a, b), -4.0f, 8.0f)) return 2;

    // PFPNACC: [a0-a1, b0+b1] = [3-7=-4, 10+2=12]
    if (!feq2(_m_pfpnacc(a, b), -4.0f, 12.0f)) return 3;

    // PF2IW (saturated int16 sign-extended to int32)
    __m64 big = _m_from_float2(-50000.0f, 40000.0f);
    __m64 med = _m_from_float2(-123.7f, 456.9f);
    *(__m64 *)iv = _m_pf2iw(big);
    if (iv[0] != 32767 || iv[1] != -32768) return 4;
    *(__m64 *)iv = _m_pf2iw(med);
    if (iv[0] != 456 || iv[1] != -123) return 5;

    // PI2FW (low 16-bit signed int of each dword -> float)
    *(__m64 *)f = _m_pi2fw(_mm_set_pi32((int)(unsigned short)(short)-55, 77));
    _m_femms();
    if (f[0] != 77.0f || f[1] != -55.0f) return 6;

    double s = sqrt(100.0);
    if (s != 10.0) return 7;
    printf("K62P_EXT_OK swap=%.0f,%.0f pn=%.0f s=%.1f\n", f[0], f[1], 12.0f, s);
    return 0;
}
"""
        elf_k62p = os.path.join(td, "k62p.elf")
        r = compile_c(sgcc, k62p_src, elf_k62p, target="k6-2+", cwd=td, filename="k62p.c")
        check("compile ELF32 --target=k6-2+ (Enhanced 3DNow!+)", r.returncode == 0, r.stderr)
        rdk62p = run_cmd([sgcc, "--disasm", elf_k62p])
        check("disasm k6-2+ emits pswapd, pfnacc, pfpnacc, pf2iw, pi2fw, femms",
              rdk62p.returncode == 0 and "pswapd" in rdk62p.stdout
              and "pfnacc" in rdk62p.stdout and "pfpnacc" in rdk62p.stdout
              and "pf2iw" in rdk62p.stdout and "pi2fw" in rdk62p.stdout
              and "femms" in rdk62p.stdout,
              rdk62p.stderr)

        pe_k62p = os.path.join(td, "k62p_pe.exe")
        r = compile_c(sgcc, k62p_src, pe_k62p, target="k6-2+-pe", cwd=td, filename="k62p.c")
        check("compile Win32 PE32 --target=k6-2+-pe", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, "--reloc", pe_k62p])
            check("run Win32 PE32 --target=k6-2+-pe (--reloc + 3DNow!+)",
                  rr.returncode == 0 and "K62P_EXT_OK swap=77,-55 pn=12 s=10.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        le_k62p = os.path.join(td, "k62p_le.exe")
        r = compile_c(sgcc, k62p_src, le_k62p, target="k6-2+-dos32", cwd=td, filename="k62p.c")
        check("compile DOS32 LE --target=k6-2+-dos32", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, le_k62p])
            check("run DOS32 LE --target=k6-2+-dos32 (3DNow!+)",
                  rr.returncode == 0 and "K62P_EXT_OK swap=77,-55 pn=12 s=10.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        # 10d. AMD K6-III (--target=k6-3, multi-file .o link, k6-3-pe, k6-3-dos32, --cpu=k6-3+)
        ok3_1 = os.path.join(td, "k3a.o")
        ok3_2 = os.path.join(td, "k3b.o")
        r1 = compile_c(sgcc, "extern int k63_sum(int a, int b);\n#include <stdio.h>\nint main(void){ int s=k63_sum(15,27); printf(\"LK63=%d\\n\", s); return s==42 ? 0 : 1; }\n",
                       ok3_1, target="k6-3", extra=["-c"], cwd=td, filename="k3a.c")
        r2 = compile_c(sgcc, "int k63_sum(int a, int b){ return a + b; }\n",
                       ok3_2, target="k6-3", extra=["-c"], cwd=td, filename="k3b.c")
        lnk_k63 = os.path.join(td, "lnk_k63.elf")
        rl = run_cmd([sgcc, "-o", lnk_k63, ok3_1, ok3_2])
        check("compile & link multi-file k6-3 ELF32 .o",
              r1.returncode == 0 and r2.returncode == 0 and rl.returncode == 0,
              r1.stderr + r2.stderr + rl.stderr)
        if native_elf:
            rr = run_cmd([lnk_k63])
            check("native exec linked k6-3 ELF32",
                  rr.returncode == 0 and "LK63=42" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r}")

        pe_k63 = os.path.join(td, "k63_pe.exe")
        r = compile_c(sgcc, k62_src, pe_k63, target="k6-3-pe", cwd=td, filename="k62.c")
        check("compile Win32 PE32 --target=k6-3-pe", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, "--reloc", pe_k63])
            check("run Win32 PE32 --target=k6-3-pe (--reloc + 3DNow!)",
                  rr.returncode == 0 and "K62_3DNOW_OK inv=0.25 rsq=0.25 hw=4096 fv=9.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        pe_k63p = os.path.join(td, "k63p_pe.exe")
        r = compile_c(sgcc, k62p_src, pe_k63p, target="k6-3-pe", extra=["--cpu=k6-3+"], cwd=td, filename="k62p.c")
        check("compile Win32 PE32 --target=k6-3-pe --cpu=k6-3+ (K6-III+ 3DNow!+)", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, "--reloc", pe_k63p])
            check("run Win32 PE32 --target=k6-3-pe --cpu=k6-3+ (3DNow!+)",
                  rr.returncode == 0 and "K62P_EXT_OK swap=77,-55 pn=12 s=10.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

        le_k63 = os.path.join(td, "k63_le.exe")
        r = compile_c(sgcc, k62_src, le_k63, target="k6-3-dos32", cwd=td, filename="k62.c")
        check("compile DOS32 LE --target=k6-3-dos32", r.returncode == 0, r.stderr)
        if run_pe32:
            rr = run_cmd([run_pe32, le_k63])
            check("run DOS32 LE --target=k6-3-dos32 (3DNow!)",
                  rr.returncode == 0 and "K62_3DNOW_OK inv=0.25 rsq=0.25 hw=4096 fv=9.0" in rr.stdout,
                  f"rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")

    print(f"\n=== Summary: {PASSED} passed, {FAILED} failed ===")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
