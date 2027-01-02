#!/usr/bin/env python3
"""<stdio.h> の標準入力（fgets・getchar・ungetc・scanf・EOF）と標準エラーを、ターゲットごとに確かめる。

  test_sgcc_stdin.py [--sgcc <sgcc>] [--run-pe32 <..>] [--run-pe64 <..>] [--run-mz <..>] [--comrun <..>]
                     [--h10run <..>] [--s370m168 <..>]

どのターゲットでも組み立て、Linux の 2 つはその場で走らせる。ほかは実行役が渡されたときだけ走らせる
（run_* は tests/hwtest、comrun は sgnano のホスト版、h10run は HITAC 10 のもの、
s370m168 は s360s370sim のもの）。
"""
import argparse
import os
import platform
import subprocess
import sys
import tempfile

STDIN_C = r"""
#include <stdio.h>
int main(void) {
    char b[40]; int c, n, k = 0;
    fputs("to stderr\n", stderr);
    if (!fgets(b, sizeof b, stdin)) { puts("no input"); return 1; }
    printf("line: %s", b);
    c = getchar(); ungetc(c, stdin);
    if (scanf("%d", &n) != 1) return 2;
    printf("number: %d\n", n);
    while ((c = getc(stdin)) != EOF) k = k * 3 + c;
    printf("eof %d %d %d\n", k, feof(stdin) != 0, getchar() == EOF);
    return 5;
}
"""
H10_C = r"""
#include <stdio.h>
int main(void) { char b[20]; int c, n = 0; if (fgets(b, 20, stdin)) printf("[%s]", b);
  while ((c = getchar()) != EOF) n++; printf("%d\n", n); return 0; }
"""
INPUT = b"first\n42 x\n\nz\n"
# (ターゲット, 実行役, 追加の引数, 拡張子)。実行役 None は組み立てだけ
CASES = [("i386", "native32", (), ""), ("x86-64", "native64", (), ""),
         ("i386-pe", "run_pe32", (), ".exe"), ("x86-64-pe", "run_pe64", (), ".exe"), ("i386-dos32", None, (), ".exe"),
         ("i386", None, ("--fmt=flat",), ".bin"),
         ("x86", "comrun", (), ".com"), ("x86-exe", "run_mz", (), ".exe"), ("x86-exe", "run_mz", ("--model=large",), ".exe"),
         ("6502", "comrun", (), ".com"), ("z80", "comrun", (), ".com"),
         ("68000-human", "comrun", (), ".x"), ("68000-cpm", "comrun", (), ".68k"), ("68000-os9", "comrun", (), ".os9"),
         ("68000", None, (), ".68k"), ("6809", "comrun", (), ".689"), ("vax", "comrun", (), ".vax"),
         ("cray1", "comrun", (), ".cry"), ("s370", "comrun", (), ".370"), ("s370", "s370m168", (), ".obj"), ("m33-sgx", None, (), ".sgx")]
# 標準エラーを分けて出せないもの
ONE_STREAM = ("6502", "z80", "68000-cpm", "x86-exe")
# CR LF も 1 つの改行として読むもの
CRLF = ("i386-pe", "x86-64-pe", "x86", "x86-exe", "68000-human", "s370")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", default="build/sgcc")
    for n in ("run-pe32", "run-pe64", "run-mz", "comrun", "h10run", "s370m168"):
        ap.add_argument("--" + n)
    a = ap.parse_args()
    sgcc = os.path.abspath(a.sgcc)
    runners = {n: [os.path.abspath(p)] for n, p in vars(a).items() if p and n != "sgcc"}
    if platform.system() == "Linux" and platform.machine() == "x86_64":
        runners["native64"] = []
    ok = ng = 0

    def check(name, cond, detail=""):
        nonlocal ok, ng
        ok, ng = ok + bool(cond), ng + (not cond)
        if not cond:
            print(f"NG {name}: {str(detail)[:600]}")

    with tempfile.TemporaryDirectory(prefix="sgcc_stdin_") as td:
        src, h10 = os.path.join(td, "t.c"), os.path.join(td, "h.c")
        for p, s in ((src, STDIN_C), (h10, H10_C)):
            with open(p, "w") as f:
                f.write(s)
        if "native64" in runners:  # 32 ビットの実行ファイルを走らせられるカーネルか
            p = os.path.join(td, "probe")
            subprocess.run([sgcc, "--target=i386", h10, "-o", p], check=True, capture_output=True)
            os.chmod(p, 0o755)
            try:
                subprocess.run([p], stdin=subprocess.DEVNULL, capture_output=True, timeout=20)
                runners["native32"] = []
            except OSError:
                pass
        for tgt, runner, extra, ext in CASES:
            for opt in ("-Os",) if tgt in ("6502", "z80") else ("-O0", "-Os"):
                name, out = " ".join((tgt, *extra, opt)), os.path.join(td, "t" + ext)
                r = subprocess.run([sgcc, "--target=" + tgt, opt, *extra, src, "-o", out], capture_output=True, text=True)
                check(name + " builds", r.returncode == 0, r.stderr)
                if r.returncode or runner not in runners:
                    continue
                os.chmod(out, 0o755)
                for data in (INPUT, INPUT.replace(b"\n", b"\r\n")) if tgt in CRLF else (INPUT,):
                    k = 0
                    for c in b" x\n\nz\n":
                        k = k * 3 + c
                    want, err = f"line: first\nnumber: 42\neof {k} 1 1\n", "to stderr\n"
                    if tgt in ONE_STREAM:
                        want, err = err + want, ""
                    r = subprocess.run([*runners[runner], out], input=data, capture_output=True, timeout=60)
                    got = (r.stdout.decode(), r.stderr.decode())
                    if runner == "s370m168":  # 前後の知らせの行を除く
                        got = ("".join(x for x in got[0].splitlines(True) if x[0] != "["), got[1])
                    check(name + " runs", got == (want, err) and r.returncode in (5, 0), f"rc={r.returncode} {got}")
        out = os.path.join(td, "h.bin")
        r = subprocess.run([sgcc, "--target=hitac10", h10, "-o", out], capture_output=True, text=True)
        check("hitac10 builds", r.returncode == 0, r.stderr)
        if r.returncode == 0 and "h10run" in runners:
            r = subprocess.run([*runners["h10run"], "-m", "40000000", out], input=b"ab\ncd\n\x04", capture_output=True, timeout=60)
            check("hitac10 runs", b"[ab\n]3\n" in r.stdout.replace(b"\r", b""), r.stdout + r.stderr)
    print(f"test_sgcc_stdin: {ok} OK, {ng} NG")
    return 1 if ng else 0


if __name__ == "__main__":
    sys.exit(main())
