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

TARGETS = ("m33-sgx", "x86", "6502", "z80", "68000", "68000-human", "68000-cpm", "68000-os9", "cray1", "agc")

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
            for opt in ("-O0", "-Os"):
                _, image = b.compile(name, opt)
                h, e = b.host(name), b.emulate(image)
                b.check((e.stdout, e.returncode) == (h.stdout, h.returncode), f"{name}: agc {opt} runs like the host")

        # 番地の定数でないものは、今までどおり断る
        for k, line in enumerate(("int i, a[3]; int *p = &a[i];", "int *q, *p = &q[1];")):
            b.write(f"bad{k}", line + "\nint main(void) { return 0; }\n")
            r = sgcc("--target=z80", os.path.join(td, f"bad{k}.c"), "-o", os.path.join(td, "out.bin"))
            b.check(r.returncode == 1 and "not a constant expression" in r.stderr, f"refused: {line}")

        # 作りかけの DOS .EXE は選べない（.COM は今までどおり）
        path = os.path.join(td, "list.c")
        for opts in (["--target=x86-exe"], ["--target=x86", "--model=small"], ["--target=x86", "-ms"]):
            out = os.path.join(td, "out.exe")
            r = sgcc(*opts, path, "-o", out)
            b.check(r.returncode == 1 and "not implemented" in r.stderr and not os.path.exists(out),
                    f"refused: {' '.join(opts)}")
        r = sgcc("--target=x86", "--model=tiny", path, "-o", os.path.join(td, "out.com"))
        b.check(r.returncode == 0, "x86 --model=tiny builds")
        b.check("x86-exe" not in sgcc("--list-targets").stdout, "x86-exe is not listed")
        print(f"test_sgcc_regress: {b.ok} OK / {b.ng} NG")
        return 1 if b.ng else 0


if __name__ == "__main__":
    sys.exit(main())
