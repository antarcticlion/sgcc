#!/usr/bin/env python3
"""sgcc --target=agc（Apollo Guidance Computer Block II）の試験。

組んだ像を tests/agc のエミュレータで走らせ、同じソースをこの計算機の C コンパイラで
走らせた出力・終了コードと比べる。実機の ROM（36 バンク x 1,024 語 = 36,864 語）に
分けて置く大きなプログラムも含む。
"""

import argparse
import concurrent.futures
import os
import random
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROM_WORDS = 36 * 1024

PRE = """#include <stdio.h>
#include <string.h>
#include <setjmp.h>
#define PAD8(v) v = (v + 3) % 700; v = (v * 2) % 690; v = (v + 5) % 680; v = (v - 9) % 670; \\
    v = (v + 1) % 700; v = (v * 3) % 200; v = (v + 7) % 300; v = (v + 2) % 77;
#define PAD64(v) PAD8(v) PAD8(v) PAD8(v) PAD8(v) PAD8(v) PAD8(v) PAD8(v) PAD8(v)
"""

# 固定の領域（2,048 語）に収まるもの
SMALL = {
    "hello": """
int main(void) {
    puts("APOLLO 11");
    printf("d=%d,%d,%d x=%x s=%s c=%c %%\\n", 0, 42, -123, 677, "LM", '!');
    return 7;
}
""",
    "ptr_table": """
const char *names[3] = {"ALPHA", "BRAVO", "CHARLIE"};
struct P { const char *n; int v; };
struct P ps[2] = {{"ONE", 1}, {"TWO", 2}};
int main(void) {
    int i;
    for (i = 0; i < 3; i++) puts(names[i]);
    for (i = 0; i < 2; i++) printf("%s %d\\n", ps[i].n, ps[i].v);
    return 0;
}
""",
    "control": """
int g = 5, a[5] = {5, -4, 3, -2, 1};
int fact(int n) { return n <= 1 ? 1 : n * fact(n - 1); }
int main(void) {
    int i, s = 0;
    for (i = 0; i < 5; i++) { if (i == 3) continue; s += a[i]; }
    while (s < 20) s += g;
    do { s--; } while (s > 18);
    switch (s) { case 17: puts("17"); case 18: puts("18"); break; default: puts("?"); }
    printf("%d %d %d\\n", s, fact(7), (s ^ 5) | (s & 3) << 2);
    return s;
}
""",
}

# バンクに分けないと入らないもの
LARGE = {
    # 1 バンク（1,024 語）を越える関数、ループと switch をまたぐ分割、関数へのポインタ
    "split": """
int g0 = 3, ga[4] = {1, -2, 3, -4};
const char *names[3] = {"ALPHA", "BRAVO", "CHARLIE"};
char buf[20];
int sum(const char *p) { int s = 0; while (*p) { s = (s * 3 + *p) % 1009; p++; } return s; }
int f0(int a, int b) { int x = a; PAD64(x) return x + b; }
int f1(int a, int b) {
    int x = a, i;
    for (i = 0; i < 3; i++) { PAD64(x) if (x == 9999) break; PAD64(x) if (x < 0) continue; x++; }
    return x + b;
}
int f2(int a, int b) {
    switch (a) { case 0: b++; PAD64(b) break; case 1: PAD64(b) b--; break; default: b = 5; }
    return b;
}
int rec(int n) { if (n <= 1) return n; return (rec(n - 1) + rec(n - 2)) % 1000; }
int (*tab[3])(int, int) = {f0, f1, f2};
int main(void) {
    int i;
    printf("%d %d\\n", f0(1, 2), f1(3, 4));
    printf("%d %d %d\\n", f2(0, 5), f2(1, 6), f2(2, 7));
    for (i = 0; i < 3; i++) printf("%s %d %d\\n", names[i], sum(names[i]), tab[i](i, 9));
    strcpy(buf, names[2]);
    printf("%s %d %d\\n", buf, (int)strlen(names[1]), strcmp("BRAVO", names[1]));
    printf("%d %d %d\\n", rec(10), g0, ga[1] + ga[3]);
    return 6;
}
""",
    # ほかのバンクから戻る setjmp / longjmp
    "setjmp": """
jmp_buf jb;
int pad1(int x) { PAD64(x) return x; }
int pad2(int x) { PAD64(x) PAD64(x) return x; }
void deep(int n) { if (n == 0) longjmp(jb, 5); deep(n - 1); }
int main(void) {
    int r = pad1(3) + pad2(4);
    printf("%d\\n", r);
    r = setjmp(jb);
    if (r == 0) deep(4);
    printf("back %d %d\\n", r, pad2(r));
    return r;
}
""",
}


def many_functions(count, seed):
    """小さい関数をたくさん並べる（バンク 32..35 = スーパーバンクまで詰める）"""
    r = random.Random(seed)
    o = [PRE, "int g = 3; jmp_buf jb;",
         "int sum(const char *p) { int s = 0; while (*p) { s = (s * 3 + *p) % 1009; p++; } return s; }"]
    for i in range(count):
        call = f" + f{r.randrange(max(1, i // 3))}(b)" if i >= 5 and r.random() < .5 else ""
        text = f' + sum("S{i} {"x" * r.randint(0, 9)}")' if i % 5 == 0 else ""
        o.append(f"int f{i}(int a) {{ int b = (a * {r.randint(2, 9)} + {i}) % 97; "
                 f"if (b > {r.randint(5, 80)}) b -= {r.randint(1, 60)}; else b += g; "
                 f"return (b{call}{text}) % 811; }}")
    o.append("int (*tab[8])(int) = {%s};" % ", ".join(f"f{r.randrange(count)}" for _ in range(8)))
    o.append(f"void thr(int a) {{ g = f{count - 1}(a) % 7; longjmp(jb, 9); }}")
    groups = range(0, count, 40)
    for k in groups:
        body = " ".join(f"t = (t + f{i}(t % 50)) % 700;" for i in range(k, min(count, k + 40)))
        o.append(f"int grp{k}(int t) {{ {body} return t; }}")
    o.append("int main(void) { int i, t = 1;")
    o += [f'    t = grp{k}(t); printf("%d\\n", t);' for k in groups]
    o.append('    for (i = 0; i < 8; i++) printf("%d ", tab[i](i));')
    o.append('    puts(""); t = setjmp(jb); if (!t) thr(4); printf("%d %d\\n", t, g); return 9; }')
    return "\n".join(o) + "\n"


class Bench:
    def __init__(self, sgcc, td):
        self.sgcc, self.td = sgcc, td
        self.cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
        self.ok = self.ng = 0
        self.run_bin = os.path.join(td, "agc_run")

    def check(self, cond, label):
        self.ok, self.ng = self.ok + bool(cond), self.ng + (not cond)
        print(("OK  " if cond else "NG  ") + label, flush=True)

    def build(self):
        src = [os.path.join(HERE, "agc", f) for f in ("agc_run.c", "agc_cpu.c")]
        subprocess.run([self.cc, "-std=c11", "-O2", "-Wall", "-Wextra", *src, "-o", self.run_bin], check=True)

    def compile(self, name, *opts, ext=".agc"):
        out = os.path.join(self.td, name + ext)
        if os.path.exists(out):
            os.unlink(out)
        r = subprocess.run([self.sgcc, "--target=agc", *opts, os.path.join(self.td, name + ".c"), "-o", out],
                           capture_output=True, text=True, timeout=60)
        return r, out

    def emulate(self, image):
        return subprocess.run([self.run_bin, image], capture_output=True, timeout=60)

    def host(self, name):
        exe = os.path.join(self.td, name + ".host")
        subprocess.run([self.cc, "-w", "-O0", "-fno-builtin", os.path.join(self.td, name + ".c"), "-o", exe],
                       check=True)
        return subprocess.run([exe], capture_output=True, timeout=20)

    def write(self, name, src):
        with open(os.path.join(self.td, name + ".c"), "w", encoding="utf-8") as f:
            f.write(src)


def words(path):
    return os.path.getsize(path) // 2 if os.path.exists(path) else -1


def banks_used(listing):
    with open(listing, encoding="utf-8") as f:
        return {int(ln.split()[1], 8) for ln in f if ln.split()[:1] == ["BANK"]}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as td:
        b = Bench(os.path.abspath(args.sgcc), td)
        if not b.cc:
            print("SKIP: no host C compiler")
            return 0
        b.build()
        progs = {k: PRE + v for k, v in {**SMALL, **LARGE}.items()}
        progs["super"] = many_functions(152, 2)
        for name, src in progs.items():
            b.write(name, src)

        def one(name):
            r, image = b.compile(name)
            return name, r, image, b.host(name), b.emulate(image) if r.returncode == 0 else None

        with concurrent.futures.ThreadPoolExecutor(3) as ex:
            for name, r, image, h, e in ex.map(one, progs):
                b.check(r.returncode == 0, f"{name}: compile ({words(image)} words) {r.stderr.strip()[:200]}")
                b.check(e is not None and (e.stdout, e.returncode) == (h.stdout, h.returncode),
                        f"{name}: same output as the host (rc {h.returncode})")
                small = name in SMALL
                b.check((words(image) <= 2048) == small and words(image) <= ROM_WORDS,
                        f"{name}: {'fixed-fixed only' if small else 'uses the ROM banks'}")

        # スーパーバンク（040..043）まで使っていること
        r, listing = b.compile("super", "-S", ext=".s")
        b.check(r.returncode == 0 and max(banks_used(listing)) >= 0o40, "super: banks 040..043 are used")

        # 実機の ROM 丸ごとの像（--fmt=vagc）: 36,864 語、奇数パリティ、同じ動き
        r, rope = b.compile("split", "--fmt=vagc", ext=".rope")
        with open(rope, "rb") as f:
            data = f.read()
        ws = [data[i] << 8 | data[i + 1] for i in range(0, len(data), 2)]
        b.check(len(ws) == ROM_WORDS and all(bin(w).count("1") & 1 for w in ws),
                "rope image: 36,864 words with odd parity")
        e, h = b.emulate(rope), b.host("split")
        b.check((e.stdout, e.returncode) == (h.stdout, h.returncode), "rope image: same output")

        # 毎回同じ像
        first = open(b.compile("split")[1], "rb").read()
        b.check(first == open(b.compile("split")[1], "rb").read(), "same image every time")

        # 断るもの
        b.write("toobig", many_functions(190, 3))
        r, image = b.compile("toobig")
        b.check(r.returncode != 0 and "does not fit in the AGC ROM" in r.stderr and not os.path.exists(image),
                "a program over 36,864 words is an error")
        b.write("longstr", PRE + 'int main(void) { int x = 1; const char *p = "%s"; PAD64(x) PAD64(x) '
                'return p[3] + x; }\n' % ("A" * 1100))
        r, _ = b.compile("longstr")
        b.check(r.returncode != 0 and "string literal" in r.stderr, "a string longer than a bank is an error")
        r = subprocess.run([b.sgcc, "--fmt=vagc", os.path.join(td, "hello.c"), "-o", os.path.join(td, "x")],
                           capture_output=True, text=True)
        b.check(r.returncode != 0, "--fmt=vagc is refused for other targets")
        print(f"test_sgcc_agc: {b.ok} OK / {b.ng} NG")
        return 1 if b.ng else 0


if __name__ == "__main__":
    sys.exit(main())
