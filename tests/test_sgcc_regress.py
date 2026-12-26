#!/usr/bin/env python3
"""直した不具合が戻っていないかの試験（どのターゲットにも関わるもの）。

各 CPU 向けに組めることを見る。AGC の像は tests/agc のエミュレータで走らせ、
この計算機の C コンパイラで組んだものと出力を比べる。
"""

import argparse
import os
import subprocess
import sys
import tempfile

from test_sgcc_agc import Bench

TARGETS = ("m33-sgx", "x86", "6502", "z80", "68000", "68000-human", "68000-cpm", "68000-os9", "cray1", "agc", "agc-64k")

PROGS = {
    # 自分を指す構造体（連結リスト・木・互いに指し合うもの）で、型をたどり続けて止まっていた
    "list": r"""
#include <stdio.h>
struct tree;
struct node { struct node *next; int v; struct tree *t; };
struct tree { struct node *head; struct tree *l, *r; int (*fn)(struct tree *, struct node *); };
static struct node a, b, c;
static struct tree root, leaf;
static int count(struct tree *t, struct node *n) { int k = 0; while (n) { k += n->v; n = n->next; } return k + (t->l ? 100 : 0); }
int main(void) {
    a.next = &b; b.next = &c; a.v = 1; b.v = 2; c.v = 4; a.t = &root; root.l = &leaf; root.fn = count; leaf.fn = count; leaf.head = &b;
    printf("%d %d\n", a.t->fn(a.t, &a), a.t->l->fn(a.t->l, a.t->l->head));
    return 0;
}
""",
    # 大域の初期値に、配列の要素やメンバーの番地を書けなかった（C99 6.6 の番地の定数）
    "ginit": r"""
#include <stdio.h>
struct S { int v; int a[3]; char c[4]; };
struct S ss[9] = { { 1, { 2, 3, 4 }, "ab" }, { 5, { 6, 7, 8 }, "cd" }, { 9, { 10, 11, 12 }, "ef" } };
int big[20] = { 0, 1, 2, 3, 4, 5 };
int mat[3][4] = { { 1, 2, 3, 4 }, { 5, 6, 7, 8 }, { 9, 10, 11, 12 } };
int *p1 = &big[3], *p2 = big + 4, *p3 = &mat[2][1], *p4 = mat[1], *p5 = &ss[1].a[2], *p6 = ss[2].a, *p7 = &(&ss[1])->v;
struct S *s1 = &ss[2];
char *c1 = &ss[1].c[1], *c2 = ss[2].c;
int *tab[3] = { &mat[0][3], mat[2], &big[5] };
struct { int n; int *p; } rec[2] = { { 1, &big[2] }, { 2, &ss[0].a[0] } };
static int off = (int)&((struct S *)0)->a[1] - (int)&((struct S *)0)->a[0];
int main(void) {
    static int *lp = &mat[1][2];
    printf("%d %d %d %d %d %d %d\n", *p1, *p2, *p3, *p4, *p5, *p6, *p7);
    printf("%d %c %c %d %d %d %d %d %d\n", s1->v, *c1, *c2, *tab[0], tab[1][3], *tab[2], *rec[0].p, *rec[1].p, *lp);
    printf("%d\n", off == (int)sizeof(int));
    return 0;
}
""",
}

# 構造体の値渡しと、構造体を返す関数（AGC の標準と 64K 語の拡張）
BYVAL = r"""
#include <stdio.h>
#include <stdarg.h>
struct P { int x, y; char t; };
struct W { int v[5]; struct P p; };
struct O { int a; };
union U { int i; struct P p; };
const struct P kp = { 11, 12, 13 };
struct W gw = { { 1, 2, 3, 4, 5 }, { 6, 7, 8 } };
static struct P mk(int a, int b) { struct P r; r.x = a; r.y = b; r.t = 5; return r; }
static struct O one(int a) { struct O o; o.a = a; return o; }
static struct W wide(struct W w, struct P p, struct O o) { w.v[o.a]++; w.p = p; return w; }
static int va(int n, struct P p, ...) { va_list ap; int t = p.x * 100 + p.y, i; va_start(ap, p); for (i = 0; i < n; i++) t += va_arg(ap, int); va_end(ap); return t; }
static int vs(int n, ...) { va_list ap; int t = 0; va_start(ap, n); while (n--) { struct P p = va_arg(ap, struct P); t = t * 3 + p.x - p.y; } va_end(ap); return t; }
static struct P rec(struct P p, int n) { if (n == 0) return p; p.x += n; p.t++; return rec(rec(p, n - 1), n - 1); }
static union U un(int a) { union U u; u.p = mk(a, a + 1); return u; }
static int sumw(struct W w) { int i, t = 0; for (i = 0; i < 5; i++) t = t * 2 + w.v[i]; return t + w.p.x + w.p.y + w.p.t; }
int main(void) {
  struct P a, b, *pp = &a; struct W w; struct P (*fp)(int, int) = mk; int k;
  a = b = mk(1, 2); printf("%d %d %d %d\n", a.x, a.y, b.x, b.t);
  a = kp; printf("%d %d %d\n", a.x, a.y, a.t);
  printf("%d %d\n", mk(3, 4).x + mk(5, 6).y, one(7).a);
  w = wide(gw, kp, one(2)); printf("%d %d %d\n", w.v[2], gw.v[2], w.p.t);
  printf("%d %d\n", sumw(wide(w, mk(20, 21), one(0))), wide(w, a, one(4)).v[4]);
  printf("%d\n", va(3, mk(2, 3), 4, 5, 6)); printf("%d\n", vs(3, mk(9, 1), kp, a));
  for (k = 0; k < 3; k++) { b = rec(mk(k, 1), k); printf("%d %d\n", b.x, b.t); }
  *pp = fp(30, 31); printf("%d %d\n", pp->x, fp(8, 9).y);
  b = k > 1 ? mk(40, 41) : a; printf("%d %d\n", b.x, a.y);
  printf("%d %d\n", un(50).i, un(51).p.y); a = mk(60, 61); printf("%d\n", a.y); printf("%d\n", (k++, mk(k, 5)).x);
  return 0;
}
"""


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

        def sgcc(*opts):
            return subprocess.run([b.sgcc, *opts], capture_output=True, text=True, timeout=60)

        for name, src in PROGS.items():
            b.write(name, src)
            path = os.path.join(td, name + ".c")
            for tgt in TARGETS:
                # OS-9 の -O0 は、printf を使うだけで分岐の届く範囲（16 ビット）を越える
                for opt in (("-Os",) if tgt == "68000-os9" else ("-O0", "-Os")):
                    r = sgcc(f"--target={tgt}", opt, path, "-o", os.path.join(td, "out.bin"))
                    b.check(r.returncode == 0, f"{name}: {tgt} {opt} builds {r.stderr.strip()[:120]}")

        b.write("byval", BYVAL)
        for tgt in ("agc", "agc-64k"):
            for name in ("byval", *PROGS):
                h = b.host(name)
                for opt in ("-O0", "-Os"):
                    image = os.path.join(td, "x.agc")
                    r = sgcc(f"--target={tgt}", opt, os.path.join(td, name + ".c"), "-o", image)
                    e = b.emulate(image) if r.returncode == 0 else r
                    b.check((e.stdout, e.returncode) == (h.stdout, h.returncode), f"{name}: {tgt} {opt} runs like the host")

        # 番地の定数でないものは、今までどおり断る
        for k, line in enumerate(("int i, a[3]; int *p = &a[i];", "int *q, *p = &q[1];")):
            b.write(f"bad{k}", line + "\nint main(void) { return 0; }\n")
            r = sgcc("--target=z80", os.path.join(td, f"bad{k}.c"), "-o", os.path.join(td, "out.bin"))
            b.check(r.returncode == 1 and "not a constant expression" in r.stderr, f"refused: {line}")

        # AGC 1's-complement negative bitfield write & agc-64k --disasm
        b.write("bfneg", """#include <stdio.h>
struct B { int a:4; int b:5; unsigned int c:3; };
int main(void) {
    struct B x;
    int v1 = -1, v2 = -5, v3 = 5;
    x.a = v1; x.b = v2; x.c = v3;
    printf("%d %d %u\\n", x.a, x.b, x.c);
    x.a = -8; x.b = -16; x.c = 7;
    printf("%d %d %u\\n", x.a, x.b, x.c);
    return 0;
}
""")
        h_bf = b.host("bfneg")
        for tgt in ("agc", "agc-64k"):
            for opt in ("-O0", "-Os"):
                image = os.path.join(td, f"bf_{tgt}_{opt}.agc")
                r = sgcc(f"--target={tgt}", opt, os.path.join(td, "bfneg.c"), "-o", image)
                e = b.emulate(image) if r.returncode == 0 else r
                b.check((e.stdout, e.returncode) == (h_bf.stdout, h_bf.returncode),
                        f"bfneg: {tgt} {opt} runs like the host")
        rd = sgcc("--disasm", os.path.join(td, "bf_agc-64k_-Os.agc"))
        b.check(rd.returncode == 0 and "AGC-64K .agc disassembly" in rd.stdout, "agc-64k --disasm")

        # x86 DOS .EXE (small) & .COM (tiny)
        path = os.path.join(td, "list.c")
        for opts in (["--target=x86-exe"], ["--target=x86", "--model=small"], ["--target=x86", "-ms"]):
            out = os.path.join(td, "out.exe")
            r = sgcc(*opts, path, "-o", out)
            b.check(r.returncode == 0 and os.path.exists(out) and open(out, "rb").read(2) == b"MZ",
                    f"builds MZ: {' '.join(opts)}")
        r = sgcc("--target=x86", "--model=tiny", path, "-o", os.path.join(td, "out.com"))
        b.check(r.returncode == 0, "x86 --model=tiny builds")
        b.check("x86-exe" in sgcc("--list-targets").stdout, "x86-exe is listed")
        print(f"test_sgcc_regress: {b.ok} OK / {b.ng} NG")
        return 1 if b.ng else 0


if __name__ == "__main__":
    sys.exit(main())
