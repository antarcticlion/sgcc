"""memcpy / memmove の確認プログラム。CPU ごとに、まとめて写す単位・後ろから写す条件が違うので、
長さ・重なりの幅（向き）・境界からのずれを組み合わせて見る。
test_sgcc_regress.py・test_sgcc_6809.py・test_sgcc_vax.py・test_sgcc_x86_models.py で使う。
"""

MEMCOPY_C = r"""
#include <stdio.h>
#include <string.h>
#ifdef __AGC__
#define SZ 90
static const int ns[] = {0, 1, 2, 7, 17, 33}, gs[] = {0, 1, 3, 8, 20};
#else
#define SZ 640
static const int ns[] = {0, 1, 2, 3, 4, 5, 7, 8, 15, 16, 17, 31, 35, 64, 67, 255, 256, 257, 300}, gs[] = {0, 1, 2, 3, 4, 8, 17, 64, 256, 300};
#endif
#define P(i) ((unsigned char)(((i) * 31 + ((i) >> 7) * 7 + 5) & 127))
unsigned char a[SZ];
static int bad;
static void one(int d, int s, int n, int mv) {
    int lo = (d < s ? d : s) - 3, hi = (d > s ? d : s) + n + 3, i;
    void *r;
    for (i = lo; i < hi; i++) a[i] = P(i);
    r = mv ? memmove(a + d, a + s, (size_t)n) : memcpy(a + d, a + s, (size_t)n);
    if (r != a + d) bad = 1;
    for (i = lo; i < hi; i++) if (a[i] != (i >= d && i < d + n ? P(i - d + s) : P(i))) bad = 1;
}
int main(void) {
    int i, j, k = 0;
    void *(*f)(void *, const void *, size_t) = memmove;
    for (i = 0; i < (int)(sizeof ns / sizeof ns[0]); i++)
        for (j = 0; j < (int)(sizeof gs / sizeof gs[0]); j++) {
            int n = ns[i], g = gs[j], b = 4 + (k++ & 3);
            one(b + g, b, n, 1);
            one(b, b + g, n, 1);
            if (g >= n) one(b + g, b, n, 0);
        }
    for (i = 0; i < 20; i++) a[i] = P(i);
    f(a + 1, a, 15);
    for (i = 1; i < 16; i++) if (a[i] != P(i - 1)) bad = 1;
    puts(bad ? "NG" : "copies ok");
    return bad;
}
"""

# 64 KB を越える長さ
MEMCOPY_BIG_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define N 70001L
#define P(i) ((unsigned char)((i) * 7 + ((i) >> 8) * 3))
static int differs(const unsigned char *p) { long i; for (i = 0; i < N; i++) if (p[i] != P(i)) return 1; return 0; }
int main(void) {
    unsigned char *a = malloc(N + 200), *b = malloc(N + 200);
    long i;
    if (!a || !b) { puts("no memory"); return 9; }
    for (i = 0; i < N; i++) a[i] = P(i);
    memcpy(b + 3, a, N);
    printf("%d", differs(b + 3));
    memmove(a + 100, a, N);
    printf("%d", differs(a + 100));
    memmove(a + 99, a + 100, N);
    printf("%d", differs(a + 99));
    memmove(a + 100, a + 99, N);
    printf("%d\n", differs(a + 100));
    return 0;
}
"""
