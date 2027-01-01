#!/usr/bin/env python3
"""直した不具合が戻っていないかの試験（どのターゲットにも関わるもの）。

各 CPU 向けに組めることを見る。AGC の像は tests/agc のエミュレータで走らせ、
この計算機の C コンパイラで組んだものと出力を比べる。
"""

import argparse
import os
import platform
import subprocess
import sys
import tempfile

from memcopy_src import MEMCOPY_BIG_C, MEMCOPY_C
from test_sgcc_agc import EXE, Bench

TARGETS = ("m33-sgx", "x86", "6502", "z80", "68000", "68000-human", "68000-cpm", "68000-os9", "cray1", "agc", "agc-64k", "s370", "hitac10", "6809", "6809-os9", "vax", "vax-bsd")

PROGS = {
    # 構造体の右辺値のメンバー。k ? a : b を int とみなして、代入・引数・戻り値も一部しか写していなかった
    "rvalue": r"""
#include <stdio.h>
struct In { int p; char q[3]; };
struct S { int x; char c; int a[3]; struct In in; };
union U { int i; int w[2]; };
struct S ga, gb, arr[2]; int k, calls;
struct S mk(int v) { struct S s = { v, 2, { v, v * 2, v * 3 }, { v + 7, { 1, 2, 3 } } }; calls++; return s; }
int side(void) { calls += 10; return 1; }
struct S *pick(int i) { calls += 100; return &arr[i]; }
struct S sel(void) { return k ? ga : gb; }
int sum(struct S s) { return s.x + s.a[2] + s.in.p; }
int main(void) {
    static struct S a, b, d; union U u = { 11 }, w = { 22 }; int v;
    a = mk(1); b = mk(2); ga = a; gb = b; arr[0] = a; arr[1] = b;
    for (k = 0; k < 2; k++) {
        struct S e = k ? a : b;
        printf("%d %d %d\n", (k ? a : b).x, (k ? a : b).a[2], (k ? a : b).in.q[1]);
        printf("%d %d %d\n", (k ? u : w).i, sum(k ? a : b), e.a[1]);
        d = k ? ga : gb; printf("%d %d\n", d.in.p, sel().a[2]);
        printf("%d\n", (k ? mk(5) : b).x + (k ? a : mk(6)).a[1]);
    }
    k = 0;
    printf("%d\n", (d = a).x); printf("%d\n", (d = mk(7)).in.p); printf("%d\n", d.a[2]);
    printf("%d\n", (*pick(0) = b).a[1]); printf("%d\n", (side(), a).x); printf("%d\n", (d = ga = b).a[2]);
    v = ((k = 1, a)).in.p; printf("%d %d\n", v, k);
    printf("%d\n", (k ? a : (side() ? b : ga)).x); printf("%d\n", ((struct S){ 8, 9 }).c);
    printf("%d\n", calls);
    return (k ? *pick(1) : a).x;
}
""",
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
# CPU ごとの memcpy / memmove
PROGS["copies"] = MEMCOPY_C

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
# AGC は 1 の補数の機械。PC と同じ答えになる書き方のものを集めてある。
AGC_ARITH = {
    # 計算の結果の 0 が「マイナス 0」（すべて 1）になり、続けてのビット演算などが狂っていた
    "negzero": r"""
#include <stdio.h>
int z = 0, five = 5, m4 = -4, four = 4, m1 = -1; int buf[8] = { 10, 11, 12, 13, 14, 15, 16, 17 };
struct B { unsigned a : 3; unsigned b : 4; } bf;
int id(int x) { return x; }
int main(void) {
  int a = five, b = five, i, x; unsigned u; char c;
  printf("sub %d\n", (a - b) & 7); printf("add %d\n", (m4 + four) & 7); printf("neg %d\n", -z & 7);
  printf("mul %d\n", (z * m4) & 7); printf("mul %d\n", (m4 * z) & 7); printf("div %d\n", (z / m4) & 7); printf("div %d\n", (m1 / four) & 7);
  printf("mod %d\n", (m4 % four) & 7); printf("or %d\n", (a - b) | 8); printf("xor %d\n", (a - b) ^ 3);
  printf("shl %d\n", (a - b) << 2); printf("shr %d\n", (a - b) >> 2);
  x = m1; x++; printf("inc %d\n", x & 7); x = m1; ++x; printf("inc %d\n", x & 7); x = 1; x--; printf("dec %d\n", x & 7);
  x = m4; x += four; printf("+= %d\n", x & 7); x = five; x -= a; printf("-= %d\n", x & 7); x = m4; x *= z; printf("*= %d\n", x & 7);
  x = m4; x %= four; printf("%%= %d\n", x & 7); x = m4; x += 4; printf("+=k %d\n", x & 7); x = m1; x /= 2; printf("/= %d\n", x & 7);
  u = a - b; printf("u %u %x\n", u, u); c = (char)(a - b); printf("c %d\n", c); bf.a = a - b; bf.b = m4 + four; printf("bf %d %d\n", bf.a, bf.b);
  for (i = -2; i < 3; i++) printf("%d ", buf[(i + 8) & 7]); printf("\n"); buf[2] = -1; buf[2]++; printf("m %d\n", buf[2] & 7); buf[z]-=10; printf("m %d\n", buf[0] & 7);
  printf("pd %d\n", (int)(&buf[a] - &buf[b]) & 7); printf("call %d\n", id(a - b) & 7); printf("tern %d\n", (a ? a - b : 1) & 7);
  printf("sw "); switch (a - b) { case 0: printf("0\n"); break; default: printf("other\n"); } printf("not %d %d\n", !(a - b), (a - b) == 0); printf("%d %d %d\n", a - b, m4 + 4, -z);
  x = ~0; printf("all %d %d\n", a & x, a & ~z); u = 0; u = ~u; printf("%d\n", (int)(u & 12)); return (a - b) & 7;
}
""",
    # 負の値・大きすぎる値を符号なしの型へ入れたとき、その型の範囲に直していなかった
    "conv": r"""
#include <stdio.h>
#include <limits.h>
int m1 = -1, m3 = -3, m256 = -256, m300 = -300, p300 = 300, z = 0;
unsigned char g; unsigned char ga[4];
unsigned char fuc(int x) { return x; }
int take(unsigned char c) { return c; }
int main(void) {
  unsigned char c; unsigned u; signed char s;
  c = m1; printf("%d ", c); c = m3; printf("%d ", c); c = m256; printf("%d ", c); c = m300; printf("%d ", c); c = p300; printf("%d ", c); c = z; printf("%d\n", c);
  printf("%d %d %d %d\n", (unsigned char)m1, (unsigned char)(m1 - 1), fuc(m3), take(m300));
  g = m1; ga[1] = m3; printf("%d %d %d\n", g, ga[1], ga[0]); c = 0; c--; printf("%d ", c); c++; printf("%d ", c); c -= 5; printf("%d ", c); c += 10; printf("%d\n", c);
  c = 200; c = ~c; printf("%d ", c); c = -c; printf("%d ", c); c = 0xF0; c >>= 2; printf("%d ", c); c <<= 3; printf("%d ", c); c ^= 0xFF; printf("%d\n", c);
  s = m3; printf("%d\n", s); s = (signed char)-1; printf("%d\n", s);
  u = m1; printf("%d %d %d\n", u == UINT_MAX, u > 5, u + 1 == 0); u = 3; u -= 5; printf("%d %d\n", u == UINT_MAX - 1, u > 100); u = ~0u; printf("%d %d %d\n", u == UINT_MAX, (int)(u & 15), u >> 1 == UINT_MAX / 2);
  u = z - 1; printf("%d\n", (int)(u % 16)); u = UINT_MAX; u++; printf("%d\n", (int)u); printf("%d\n", (int)((unsigned)m3 & 0xFF)); printf("%d\n", (unsigned)m3 / 2 > 1000);
  return 0;
}
""",
    "unsigned": r"""
#include <stdio.h>
#ifdef __AGC__
#define W(x) (x)
#else
#define W(x) ((unsigned)(x) & 0x3FFFu)
#endif
#define P(x) printf("%u ", (unsigned)W(x))
unsigned gu = -1, gz = 0, g7 = 7, ga[3] = { -2, 5u, ~0u }; unsigned char gc = -1, gca[3] = { -2, 300, 7 };
int m1 = -1, m5 = -5, p3 = 3, z = 0; _Bool gb = 5; struct S { unsigned a : 5; int b : 5; unsigned c : 14; _Bool d : 1; } s;
unsigned fu(unsigned x) { return x; } unsigned rn(int x) { return x; } unsigned char rc(int x) { return x; } int fi(int x) { return x; }
unsigned hash(const char *p) { unsigned h = 5381; while (*p) h = h * 33 + (unsigned char)*p++; return h; }
unsigned crc(const char *p) { unsigned c = 0, i; while (*p) { c ^= (unsigned char)*p++; for (i = 0; i < 8; i++) c = (c & 1u) ? (c >> 1) ^ 0x2408u : c >> 1; } return c; }
unsigned char sum8(const char *p) { unsigned char s = 0; while (*p) s += *p++; return -s; }
unsigned lfsr(unsigned x) { return ((x >> 1) ^ (-(x & 1u) & 0x3802u)) & 0x3FFFu; }
int main(void) {
  unsigned u, v; unsigned char c, d; int i; unsigned (*pf)(unsigned) = fu; unsigned a[4]; unsigned char ca[4]; _Bool b;
  P(gu); P(gz); P(ga[0]); P(ga[1]); P(ga[2]); printf("%d %d %d %d %d\n", gc, gca[0], gca[1], gca[2], gb);
  u = m1; P(u); u = m5; P(u); u += 7; P(u); u -= 7; P(u); u = z - 1; P(u); u++; P(u); u--; P(u); --u; P(u); P(u++); P(u); P(++u); P(u); printf("\n");
  u = p3; v = 5; P(u - v); P(v - u); P(u - u); P(-u); P(-gz); P(~u); P(~~u); P(u * m1); P(m5 * v); P(u + m5); P(m5 + u); P(m5 - u); P(u - 3); P(u - 4); P(3 - u); P(2 - u); printf("\n");
  P(u & ~1); P(0x7F & ~u); P((u | 0x70) & ~0x30); P(m1 & 0xFFu); P(m5 & 0xFFu); P(u ^ m1); P(u | m5); P(u & m5); P((unsigned)~z); P(~0u & 0xFF); P(~7u); P(~g7); u &= ~2; P(u); u |= 8; u &= ~8u; P(u); printf("\n");
  P(fu(m1)); P(rn(m5)); P(pf(m5)); P(rc(m5)); P(rc(300)); P(rn(-7)); P((unsigned)m5 + 5); P((unsigned)fi(-9)); P((unsigned char)m5); P((unsigned char)~z); P((unsigned char)(m5 * 3)); printf("\n");
  c = 0; c--; P(c); c++; P(c); P(c--); P(c); c = 200; c += 100; P(c); c -= 100; P(c); c *= 3; P(c); c = ~c; P(c); c = -c; P(c); c <<= 1; P(c); c >>= 3; P(c); c ^= 0xFF; P(c); c |= m1; P(c); c &= ~4; P(c); d = c + 60; P(d); P((c = m5)); P((c += 10)); printf("\n");
  a[1] = m5; P(a[1]); a[2] = -1; P(a[2]); a[z] = z - 2; P(a[0]); a[z]--; P(a[0]); a[z] += 5; P(a[0]); ca[1] = m5; P(ca[1]); ca[z] = 256; P(ca[0]); ca[z]--; P(ca[0]); ca[2] = 300; P(ca[2]); i = p3; ca[i] = i * 100; P(ca[3]); printf("\n");
  s.a = m1; P(s.a); s.a = m5; P(s.a); s.b = m5; printf("%d ", s.b); s.b = ~z; printf("%d ", s.b); s.c = m5; P(s.c); s.c--; P(s.c); s.a++; P(s.a); s.a -= 30; P(s.a); s.d = 4; P(s.d); s.a = ~4; P(s.a); s.c = ~0; P(s.c); printf("\n");
  u = m5; printf("%d %d %d %d %d %d\n", u > 5, u > 5u, m1 < 5u, m5 < p3, (unsigned)m1 > gz, u == (unsigned)m5); printf("%d %d %d %d\n", u == -5, gu == -1, gu == ~0u, gu == ~0);
  b = 5; printf("%d ", b); b = z; printf("%d ", b); b = m5; printf("%d ", b); b = (unsigned char)256; printf("%d\n", b);
  P(gu / 3u % 1u); P((gu & 0x3FFFu) / 5); P((gu & 0x3FFFu) % 7u); P((gu & 0x3FFF) >> 3); P(gu << 2); P(1 ? u : m1); P(z ? u : m1); i = (gu & 0x3FFFu); printf("%d\n", i);
  P(hash("hello, world")); P(hash("AGC")); P(crc("123456789")); P(sum8("checksum")); for (u = 1, i = 0; i < 40; i++) u = lfsr(u); P(u); for (u = 3; u-- > 0; ) P(u); P(u); printf("\n");
  return (unsigned char)m5;
}
""",
    # _Bool へは 0 か 1 を入れる
    "bool": r"""
#include <stdio.h>
int g = 9, z = 0; char buf[3]; _Bool gb = 5, ga[2] = { 7, 0 }; struct { _Bool f; int v; } s = { 3, 4 };
_Bool tst(int x) { return x; } _Bool ptst(void *p) { return p; } int take(_Bool b) { return b; } _Bool isp(const char *p) { return *p; }
int main(void) { _Bool b = g, c = z, d = buf, e = (void *)0; int *p = &g; printf("%d %d %d %d %d %d %d\n", b, c, d, e, gb, ga[0], s.f); b = p; c = !p; d = p && g; e = g > 3; printf("%d %d %d %d\n", b, c, d, e); p = 0; b = p; s.f = -4; ga[1] = g; printf("%d %d %d\n", b, s.f, ga[1]); printf("%d %d %d %d %d %d\n", tst(6), tst(0), ptst(&g), ptst(0), take(77), isp("a")); b = 1; b += 5; printf("%d\n", b + b); return 0; }
""",
}

# 1 の補数なので PC（2 の補数）と違って当然のもの。答えは決まりから手で出した
AGC_ONES = r"""
#include <stdio.h>
#include <limits.h>
int m2 = -2, m5 = -5, z = 0;
int main(void) {
    unsigned u = -1; int m = ~7;
    printf("%d %d %d\n", m2 & 7, 255 & m5, m5 >> 1);
    printf("%d %d %d\n", ~5, ~m5, ~z == 0);
    printf("%u %u %d %d\n", UINT_MAX, u, INT_MAX, INT_MIN);
    printf("%u %u\n", 100u & ~7, 100u & (unsigned)m);
    return 0;
}
"""
AGC_ONES_OUT = "5 250 -2\n-5 5 1\n16383 16383 16383 -16383\n96 96\n"


# 32 ビットの int で、幅の狭い符号なしの型が混ざる演算。i386 で、比較・除算を符号なしでしていた。
# 幅の狭い型を返す関数の値も、型の幅にそろえていなかった
NARROW = r"""
#include <stdio.h>
int n = -5, m = 7, k = 1; unsigned short us = 17; unsigned char uc = 3; _Bool bo = 1; signed char h[2] = {42, 99};
unsigned char ra(void) { return ~k; } unsigned short rb(void) { return ~k; } signed char rc(void) { return k + 200; }
short rd(void) { return k + 40000; } _Bool re(void) { return k + 5; } unsigned char (*pa)(void) = ra;
int main(void) {
    printf("%d%d%d%d %d%d%d%d\n", n < us, n < uc, n < (unsigned short)m, n < (unsigned char)m, n >= us, n > us, us > n, n < bo);
    printf("%d %d %d %d\n", n / us, n % uc, n / (unsigned short)m, n % (unsigned char)m);
    printf("%d %d %d\n", (us - 30) < 0, (uc - 30) >> 1, (uc - 30) / 4);
    printf("%u %u %d %d %u\n", (unsigned)ra() | 1, (unsigned)rb(), (unsigned)rc() == (unsigned)-55, (unsigned)rd() > 65535u, (unsigned)re());
    printf("%d %d %.1f\n", ra() == 254, (unsigned)pa() > 255u, (double)ra());
    printf("%d %d\n", (unsigned short)(-h[0]) / 29, (unsigned short)(~h[k]) % 47);
    return 0;
}
"""

# 関数の数と 1 つの長さ（32 バンクを越えて、ROM には入る大きさ）
BANKED = {"agc": (96, 3), "agc-64k": (150, 8)}


def banked_calls(count, reps):
    """ROM のバンクをまたいで呼び合う関数の並び（スーパーバンクの向こうまで使う大きさ）"""
    src = ["#include <stdio.h>"]
    for i in range(count):
        body = " ".join(f"x = (x * {3 + (i + k) % 5} + {i % 50 + k}) % 701;" for k in range(reps + i % 4))
        call = f"if (n > 0) x += f{(i * 7 + 3) % i}(x % 100, n - 1);" if i else ""
        src.append(f"int f{i}(int x, int n) {{ {body} {call} return x % 1000; }}")
    src.append("int (*const tab[3])(int, int) = { f1, f7, f19 };")
    src.append("int main(void) { int i, s = 0;")
    src += [f"s = (s + f{i}({i}, 4)) % 5003;" + (' printf("%d ", s);' if i % 16 == 0 else "") for i in range(count)]
    src.append('for (i = 0; i < 3; i++) s += tab[i](i, 2); printf("%d\\n", s); return s % 100; }')
    return "\n".join(src) + "\n"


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
                for opt in ("-O0", "-Os"):
                    if (name, tgt, opt) == ("rvalue", "z80", "-O0"):
                        continue  # 64 KB に入らない
                    r = sgcc(f"--target={tgt}", opt, path, "-o", os.path.join(td, "out.bin"))
                    b.check(r.returncode == 0, f"{name}: {tgt} {opt} builds {r.stderr.strip()[:120]}")

        # 68000: コードが 32 KB を越えると、近い番地の形をやめて作り直す（そのとき中身が空になっていた）。
        # OS-9 は届かない先へ、初期化データの終わりの表（JMP 絶対番地）を通して飛ぶ。-c とリンクでも同じ
        b.write("m68k_big", "int g;\n" + "".join(
            f"int f{i}(int x) {{ {' '.join(f'if (x > {k * 7 + i}) x -= g + {k}; else x = x * {k % 7 + 2} + g;' for k in range(40))} return x; }}\n"
            for i in range(60)) + "int main(void) { int s = 1; " + "".join(f"s += f{i}(s);" for i in range(60)) + " return s & 63; }\n")
        src = os.path.join(td, "m68k_big.c")
        for tgt in ("68000", "68000-human", "68000-cpm", "68000-os9"):
            for opt in ("-O0", "-O1", "-Os"):
                out, obj = os.path.join(td, "big.out"), os.path.join(td, "big.o")
                r = sgcc(f"--target={tgt}", opt, src, "-o", out)
                size = os.path.getsize(out) if r.returncode == 0 else 0
                b.check(size > 60000, f"m68k_big: {tgt} {opt} ({size} bytes) {r.stderr.strip()[:120]}")
                if tgt == "68000-os9" and size:
                    with open(out, "rb") as f:
                        m = f.read()
                    at = int.from_bytes(m[0x40:0x44], "big")
                    n = int.from_bytes(m[at + 4:at + 8], "big")
                    table = m[at + 8:at + 8 + n]
                    b.check(b"\x4e\xf9\x00" in table, f"m68k_big: {tgt} {opt} has the far jump table")
                    r = sgcc(f"--target={tgt}", opt, "-c", src, "-o", obj)
                    r = sgcc(f"--target={tgt}", obj, "-o", out) if r.returncode == 0 else r
                    b.check(r.returncode == 0 and os.path.getsize(out) > 60000, f"m68k_big: {tgt} {opt} -c and link {r.stderr.strip()[:120]}")

        # この計算機で動くもの
        if platform.system() == "Linux" and platform.machine() == "x86_64":
            b.write("narrow", NARROW)
            b.write("copybig", MEMCOPY_BIG_C)
            for name, tgt in ((n, t) for n in ("rvalue", "narrow", "copies", "copybig") for t in ("x86-64", "i386")):
                h = b.host(name)
                for opt in ("-O0", "-O1", "-Os"):
                    out = os.path.join(td, name + ".out")
                    r = sgcc(f"--target={tgt}", opt, os.path.join(td, name + ".c"), "-o", out)
                    if r.returncode == 0:
                        os.chmod(out, 0o755)
                        r = b.run([out], 20)
                    b.check((r.stdout, r.returncode) == (h.stdout, h.returncode), f"{name}: {tgt} {opt} runs like the host")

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

        # AGC の算術（-0・符号なしへの変換・_Bool）と、バンクをまたぐ呼び出し
        for name, src in AGC_ARITH.items():
            b.write(name, src)
        b.write("ones", AGC_ONES)
        for tgt in ("agc", "agc-64k"):
            for opt in ("-O0", "-Os"):
                for name in (*AGC_ARITH, "ones", "banked"):
                    if name == "banked":
                        b.write(name, banked_calls(*BANKED[tgt]))
                    if name == "ones":
                        want = (AGC_ONES_OUT.encode(), 0)
                    else:
                        h = b.host(name)
                        want = (h.stdout, h.returncode)
                    image = os.path.join(td, "x.agc")
                    r = sgcc(f"--target={tgt}", opt, os.path.join(td, name + ".c"), "-o", image)
                    e = b.emulate(image) if r.returncode == 0 else r
                    b.check((e.stdout, e.returncode) == want, f"{name}: {tgt} {opt} {r.stderr.strip()[:120]}")
                    if name == "banked" and r.returncode == 0:
                        words = os.path.getsize(image) // 2
                        b.check(words > 32 * 1024, f"banked: {tgt} {opt} reaches the superbanks ({words} words)")

        # 関数へのポインタは 1 語なので、番地を取る関数は先頭の 32 バンクに置く。入らなければそう知らせる
        many = "".join(f"int g{i}(int x) {{ {'x = (x * 3 + 1) % 701; ' * 30} return x; }}\n" for i in range(70))
        many += "int (*const t[70])(int) = { " + ", ".join(f"g{i}" for i in range(70)) + " };\n"
        b.write("lowfull", many + "int main(void) { int i, s = 0; for (i = 0; i < 70; i++) s = t[i](s); return s & 63; }\n")
        r = sgcc("--target=agc-64k", os.path.join(td, "lowfull.c"), "-o", os.path.join(td, "out.bin"))
        b.check(r.returncode == 1 and "first 32 AGC ROM banks" in r.stderr, f"lowfull: {r.stderr.strip()[:160]}")

        # 引数は 16 個まで。越えたら黙って捨てずに断る
        params = ", ".join(f"int a{k}" for k in range(17))
        values = ", ".join(str(k) for k in range(17))
        b.write("args17", f"int f({params}) {{ return a16; }}\nint main(void) {{ return f({values}); }}\n")
        for tgt in ("agc", "agc-64k"):
            r = sgcc(f"--target={tgt}", os.path.join(td, "args17.c"), "-o", os.path.join(td, "out.bin"))
            b.check(r.returncode == 1 and "too many arguments" in r.stderr, f"args17: {tgt} is refused")

        # 1 語で表せない型と定数は、黙って違う答えにせず断る。語の並びとしての定数は通す
        wide = {
            "float": ("float g = 1.5f; int main(void) { return g > 1; }", "initial value"),
            "double": ("int k = 3; int main(void) { return k * 1.5 > 4; }", "floating point"),
            "llong": ("long long q; int main(void) { q = 5; return q > 1; }", "long long"),
            "const": ("int k; int main(void) { return k > 40000; }", "constant 40000"),
            "init": ("int k[2] = { 1, 40000 }; int main(void) { return k[1]; }", "initial value"),
        }
        for name, (src, why) in wide.items():
            b.write(f"wide_{name}", src + "\n")
            for tgt in ("agc", "agc-64k"):
                r = sgcc(f"--target={tgt}", os.path.join(td, f"wide_{name}.c"), "-o", os.path.join(td, "out.bin"))
                b.check(r.returncode == 1 and why in r.stderr, f"wide_{name}: {tgt} is refused {r.stderr.strip()[:120]}")
        b.write("pattern", "int k = 300; unsigned u = 0xFFFF; int main(void) "
                "{ return ((k & 0xFFFF) == 300) + ((k & 0x8000) == 0) * 2 + ((040000 & 077777) != 0) * 4 + (u == 16383u) * 8; }\n")
        for tgt in ("agc", "agc-64k"):
            image = os.path.join(td, "x.agc")
            r = sgcc(f"--target={tgt}", os.path.join(td, "pattern.c"), "-o", image)
            e = b.emulate(image) if r.returncode == 0 else r
            b.check(e.returncode == 15, f"pattern: {tgt} {e.returncode} {r.stderr.strip()[:120]}")

        # エミュレータの単体試験（標準のバンク・64K 語の拡張・像の頭）
        here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "agc")
        core = os.path.join(td, "agc_core" + EXE)
        r = subprocess.run([b.cc, "-std=c11", "-O1", "-I", here, os.path.join(here, "test_agc_core.c"),
                            os.path.join(here, "agc_cpu.c"), "-o", core], capture_output=True, text=True, timeout=60)
        e = subprocess.run([core], capture_output=True, text=True, timeout=60) if r.returncode == 0 else r
        b.check(e.stdout == "core OK\n", f"agc core {r.stderr.strip()[:200]} {e.stdout.strip()[:200]}")

        # x86 DOS .EXE (small / compact / medium / large / huge) & .COM (tiny)
        path = os.path.join(td, "list.c")
        for opts in (["--target=x86-exe"], ["--target=x86", "--model=small"], ["--target=x86", "-ms"],
                     ["--target=x86", "--model=compact"], ["--target=x86", "-mc"],
                     ["--target=x86", "--model=medium"], ["--target=x86", "-mm"],
                     ["--target=x86", "--model=large"], ["--target=x86", "-ml"],
                     ["--target=x86", "--model=huge"], ["--target=x86", "-mh"]):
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
