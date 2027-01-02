#!/usr/bin/env python3
"""--target=s370-os360 のテスト: Object Deck を作り、tests/hwtest/s370osrun.c の上で走らせる

使い方: test_sgcc_s370_os.py --sgcc <sgcc> [--s370m168 <s370m168>]
--s370m168 を渡すと、同じ .obj を s360s370sim の OS/360 サービスでも走らせて比べる。"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PASSED = 0
FAILED = 0


def check(name, cond, detail=""):
    global PASSED, FAILED
    if cond:
        PASSED += 1
        print(f"  [PASS] {name}")
    else:
        FAILED += 1
        print(f"  [FAIL] {name}: {detail}")


HELLO_C = r"""
#include <stdio.h>
int z[3000];
int main(void) { int i, s = 0; for (i = 0; i < 3000; i++) s |= z[i]; puts("hi"); printf("%d %s\n", 42 + s, "x"); return 300; }
"""
LINES_C = r"""
#include <stdio.h>
int main(void) {
    int i;
    for (i = 0; i < 300; i++) putchar('0' + i % 10);
    putchar('\n');
    for (i = 0; i < 132; i++) putchar('A' + i % 26);
    printf("\nb\ta\t|[x]{y}~^\\\r\n\n\001\n");
    for (i = 0; i < 130; i++) putchar('.');
    printf("\tT\nend");
    return 0;
}
"""
LINES = ["".join(str(i % 10) for i in range(a, min(a + 132, 300))) for a in (0, 132, 264)] + [
    "".join(chr(65 + i % 26) for i in range(132)), "b       a       |[x]{y}~^\\", "", "", "." * 130, "T", "end"]
ARGS_C = r"""
#include <stdio.h>
int main(int argc, char **argv) { int i; for (i = 1; i < argc; i++) printf("<%s>", argv[i]); return argc; }
"""
ECHO_C = r"""
#include <stdio.h>
int main(void) {
    int c, n = 0;
    printf("PROMPT? ");
    while ((c = getchar()) != EOF) { putchar(c == ' ' ? '_' : c); n++; }
    if (getchar() != EOF || getc(stdin) != EOF) return 99;
    printf("%d", n);
    return n;
}
"""
MIX_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <time.h>
#include <s370.h>
static jmp_buf jb;
static int cmp(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static void bye(void) { printf("bye\n"); }
static void deep(int n) { char b[200]; memset(b, n, sizeof b); if (n == 0) exit(7); deep(n - 1); }
int main(void) {
    char name[40]; int a, b, v[6] = {5, -3, 9, 0, 7, 1}; unsigned char tod[8];
    char *p = malloc(500000), *q; FILE *f; double d = 1.5;
    atexit(bye);
    fputs("NAME? ", stdout); fflush(stdout);
    if (!fgets(name, sizeof name, stdin)) return 2;
    name[strcspn(name, "\n")] = 0;
    if (scanf("%d %d", &a, &b) != 2) return 3;
    qsort(v, 6, sizeof v[0], cmp);
    printf("%s %d %.3f %d%d\n", name, a * b, d * a / b, v[0], v[5]);
    fprintf(stderr, "err %d\n", a); perror("X");
    f = fopen("F", "w"); printf("%d %d %d %ld\n", p != 0, f != 0, remove("F"), (long)time(0));
    memset(p, 'x', 500000); q = malloc(100000); printf("%d %d\n", q != 0, p[499999] == 'x'); free(p); free(q);
    if (setjmp(jb) == 0) longjmp(jb, 5);
    s370_wto("WTO"); s370_stck(tod); putint(-2147483647 - 1); putchar('\n');
    deep(20);
    return 1;
}
"""
MIX_OUT = ["NAME?", "ANTARCTIC 360 0.600 -39", "1 0 -1 0", "1 1", "WTO", "-2147483648", "bye"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", required=True)
    ap.add_argument("--s370m168")
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as td:
        runner = os.path.join(td, "s370osrun")
        src = os.path.join(HERE, "hwtest", "s370osrun.c")
        for cc in ("cc", "gcc", "clang"):
            if shutil.which(cc) and subprocess.run([cc, "-O2", "-o", runner, src]).returncode == 0:
                break
        else:
            print("SKIP: no C compiler")
            return 0

        def build(name, src, opt="-O1", ext=".obj", *more):
            c, o = os.path.join(td, name + ".c"), os.path.join(td, name + ext)
            with open(c, "w", encoding="utf-8") as f:
                f.write(src)
            r = subprocess.run([a.sgcc, "--target=s370-os360", opt, *more, "-o", o, c], capture_output=True, text=True)
            return (open(o, "rb").read() if r.returncode == 0 else None), r.stderr

        def run(name, deck, out, rc=0, err=(), *opts, sysin=None):
            o, cmd = os.path.join(td, "r.obj"), [runner, *opts]
            with open(o, "wb") as f:
                f.write(deck)
            if sysin is not None:
                with open(os.path.join(td, "sysin.txt"), "w", encoding="ascii") as f:
                    f.write("".join(x + "\n" for x in sysin))
                cmd += ["-sysin", os.path.join(td, "sysin.txt")]
            r = subprocess.run(cmd + [o], capture_output=True, text=True, timeout=60)
            got = (r.returncode, r.stdout.splitlines(), r.stderr.splitlines())
            check(name, got == (rc, list(out), list(err)), got)

        def real(name, deck, out, rc, *args, sysin=None):
            if not a.s370m168:
                return
            o, cmd = os.path.join(td, "r.obj"), [a.s370m168, "-q", "-n", "200000000", *args]
            with open(o, "wb") as f:
                f.write(deck)
            if sysin is not None:
                with open(os.path.join(td, "sysin.txt"), "w") as f:
                    f.write("".join(x + "\n" for x in sysin))
                cmd += ["-dd", "SYSIN=" + os.path.join(td, "sysin.txt")]
            r = subprocess.run(cmd + [o], capture_output=True, stdin=subprocess.DEVNULL, timeout=60)
            got = [x.rstrip() for x in r.stdout.decode("latin-1").splitlines()]
            check(name + " (s370m168)", (r.returncode, got) == (rc, list(out)), f"rc {r.returncode}, {got}")

        for opt in ("-O0", "-O1", "-Os"):
            d, e = build("hello", HELLO_C, opt)
            check(f"{opt} hello builds", d, e)
            if d:
                run(f"{opt} hello, exit code 300 & 255", d, ["hi", "42 x"], 44)
                real(f"{opt} hello", d, ["hi", "42 x"], 44)
            d, e = build("mix", MIX_C, opt)
            check(f"{opt} library program builds", d, e)
            if d:
                data = ["ANTARCTIC", "12", "  30"]
                run(f"{opt} library program", d, MIX_OUT, 7, ["err 12", "X: error"], sysin=data)
        if d:
            run("no SYSTERM: to SYSPRINT", d, MIX_OUT[:2] + ["err 12", "X: error"] + MIX_OUT[2:], 7, (),
                "-nodd", "SYSTERM", sysin=data)
        d, e = build("lines", LINES_C)
        check("lines builds", d, e)
        if d:
            run("132 columns, tabs, control characters, last line", d, LINES)
            real("lines", d, LINES, 0)
            run("another load address", d, LINES, 0, (), "-at", "41230")
            run("no SYSPRINT", d, [], 0, (), "-nodd", "SYSPRINT")
            run("region too small", d, [], 16, (), "-region", "10000")
            run("small region", d, LINES, 0, (), "-region", "16000")
        d, e = build("args", ARGS_C)
        check("args builds", d, e)
        if d:
            run("PARM", d, ["<Ab><c,d=[1]>"], 3, (), "-parm", " Ab  c,d=[1] ")
            real("PARM", d, ["<Ab><c,d=[1]>"], 3, "-parm", " Ab  c,d=[1] ")
            run("empty PARM", d, [], 1)
            run("long PARM", d, ["<" + "x" * 100 + ">"], 2, (), "-parm", "x" * 100)
            run("CMS tokens", d, ["<ONE><TWOTHREE><(><X>"], 5, (),
                "-cms", "args", "one", "twothreefour", "(", "x", "--")
            run("CMS, no arguments", d, [], 1, (), "-cms", "args", "--")
            run("CMS START without arguments", d, [], 1, (), "-cms", "--")
            many = ["a%02d" % i for i in range(40)]
            got = "".join("<A%02d>" % i for i in range(15))
            run("CMS, too many tokens", d, [got], 16, (), "-cms", "args", *many, "--")
        d, e = build("echo", ECHO_C)
        check("echo builds", d, e)
        if d:
            data, out = ["one  two", "", " [x]"], ["PROMPT?", "one__two", "", "_[x]", "15"]
            run("SYSIN F 80, prompt first", d, out, 15, sysin=data)
            real("SYSIN", d, out, 15, sysin=data)
            run("SYSIN V keeps blanks", d, ["PROMPT?", "a_", "", "4"], 4, (), "-v", sysin=["a ", ""])
            run("empty SYSIN", d, ["PROMPT?", "0"], 0, sysin=[])
            run("no SYSIN", d, ["PROMPT? 0"], 0)
            run("80 full columns", d, ["PROMPT?", "y" * 80, "81"], 81, sysin=["y" * 80])
        # main の無いもの・使えない関数は、作るときに知らせる
        for src, word in (("#include <gfx.h>\nint main(void) { gfx_open(); return 0; }", "gfx_open"),
                          ("#include <s370.h>\nint main(void) { char b[8]; return s370_stidp(b); }", "s370_stidp"),
                          ("int f(void) { return 0; }", "main")):
            d, e = build("bad", src)
            check(f"error for {word}", d is None and word in e, e)
        d, e = build("asm", HELLO_C, "-O1", ".s", "-S")
        check("-S", d and b"SVC" in d.upper(), e)
        # 利用者が同じ名前の関数を持つとき
        d, e = build("own", "int putchar(int c) { return c + 1; }\nint puts(const char *s);\n"
                     "int main(void) { puts(\"own\"); return putchar(4); }")
        check("own putchar builds", d, e)
        if d:
            run("own putchar", d, ["own"], 5)
    print(f"test_sgcc_s370_os: {PASSED} passed, {FAILED} failed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
