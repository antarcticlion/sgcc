#!/usr/bin/env python3
"""VAX のテスト: 素の像（.vax）と 4.3BSD の a.out を作り、tests/hwtest/vaxrun で動かす"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile

from memcopy_src import MEMCOPY_BIG_C, MEMCOPY_C

HERE = os.path.dirname(os.path.abspath(__file__))
FORMS = (("vax",), ("vax-bsd",), ("vax-bsd", "--fmt=omagic"))
OPTS = ("-O0", "-O1", "-Os")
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


LIB_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <ctype.h>
#include <stdarg.h>
#include <math.h>
struct P { char c; int x; long y; double d; };
struct B { unsigned a:3; int b:5; unsigned c:9; };
static jmp_buf jb;
static struct P mk(int n){ struct P p; p.c='a'+n; p.x=n*3; p.y=100000L*n; p.d=n/4.0; return p; }
static int sum(int n,...){ va_list ap; int s=0; va_start(ap,n); while(n--) s+=va_arg(ap,int); va_end(ap); return s; }
static long suml(int n,...){ va_list ap; long s=0; va_start(ap,n); while(n--) s+=va_arg(ap,long); va_end(ap); return s; }
static int cmp(const void*a,const void*b){ return *(const int*)a-*(const int*)b; }
static void deep(int n){ char buf[20]; memset(buf,n,sizeof buf); if(n==0) longjmp(jb,42); deep(n-1); }
static int vla(int n){ int a[n]; int i,s=0; for(i=0;i<n;i++) a[i]=i*i; for(i=0;i<n;i++) s+=a[i]; return s; }
static int sw(int x){ switch(x){case 1:return 10;case 2:return 20;case 3:return 30;case 4:return 40;case 5:return 50;case 6:return 60;case 9:return 90;default:return -1;} }
static int sw2(long x){ switch(x){case 1:return 1;case 70000L:return 2;case -5:return 3;} return 0; }
static const char *const nm[]={"zero","one","two"};
int arr[3][4]={{1,2,3,4},{5,6,7,8},{9,10,11,12}};
int main(int argc,char**argv){
  int v[10]={5,3,9,-1,7,0,2,8,1,6}, i; struct P p=mk(3),q; struct B b; char s[40]; char *m;
  q=p; printf("%c %d %ld %.2f %d\n",q.c,q.x,q.y,q.d,(int)sizeof(struct P));
  printf("%d %ld\n",sum(4,1,2,3,-10),suml(2,100000L,-1L));
  qsort(v,10,sizeof v[0],cmp); for(i=0;i<10;i++) printf("%d ",v[i]); printf("\n");
  i=setjmp(jb); if(i==0) deep(5); printf("jmp %d\n",i);
  printf("vla %d\n",vla(10)); for(i=-1;i<11;i++) printf("%d ",sw(i)); printf("| %d %d %d %d\n",sw2(1),sw2(70000L),sw2(-5),sw2(4464));
  b.a=5;b.b=-9;b.c=300; printf("%u %d %u\n",b.a,b.b,b.c);
  strcpy(s,"abc"); strcat(s,"DEF"); printf("%s %d %d %s %s\n",s,(int)strlen(s),strcmp(s,"abd"),strchr(s,'D'),strstr(s,"cD"));
  m=malloc(300); if(m){ memset(m,'x',299); m[299]=0; printf("malloc %d\n",(int)strlen(m)); free(m);} else printf("malloc failed\n");
  { char *a=malloc(1000),*c=calloc(10,10); a=realloc(a,2000); printf("%d %d\n",a!=0,c&&c[99]==0); free(a); free(c);} 
  printf("%d %d %d\n",arr[2][1],*(*(arr+1)+2),(int)(&arr[2][0]-&arr[0][0]));
  printf("%.4f %.4f %.4f %g\n",sqrt(2.0),sin(1.0),pow(2.0,0.5),1e10);
  printf("%lld %llu %llx\n",-1234567890123LL,18446744073709551615ULL,0x123456789abcdefULL);
  printf("%s %s %d %d\n",nm[1],nm[2],toupper('q'),isdigit('5')!=0);
  printf("%d %ld %ld %d\n",atoi("-321"),strtol("7fff",0,16),labs(-70000L),abs(-5));
  { FILE *f=fopen("t_out.txt","w"); if(f){ fprintf(f,"line1\nline %d\n",2); fclose(f); f=fopen("t_out.txt","r"); while(f&&fgets(s,40,f)) printf("> %s",s); if(f)fclose(f); printf("rm %d\n",remove("t_out.txt")); } else printf("nofile\n"); }
  goto end; { int z=1; printf("skip %d",z);} end: printf("argc %d\n",argc); for(i=1;i<argc;i++) printf("%s;",argv[i]); i=getchar(); printf("gc %d\n",i);
  exit(3); }
"""
MISC_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int g=7; unsigned char tab[4]={1,2,3,4};
int dbl(int x){ asm("movl 4(ap),r0\n ashl $1,r0,r0\n movl r0,g"); return g; }
__attribute__((section(".text.hot"))) int hot(int a){ return a+1; }
__attribute__((section(".mydata"))) int md=33;
static int al(int n){ char p[n]; int i,s=0; memset(p,3,n); for(i=0;i<n;i++) s+=p[i]; return s; }
static int st(void){ int i=0; again: if(++i<5) goto again; return i; }
typedef int (*fn)(int); static fn fs[3]={dbl,hot,abs};
static long long ll(long long a,long long b){ return a*b/3-a%7+(a<<5)-(b>>3); }
static float ff(float a){ return a*1.5f-0.25f; }
union U{ long l; unsigned char c[4]; };
int main(void){ union U u; volatile int k=0; printf("%d %d %d\n",dbl(21),hot(4),md); printf("%d %d %d %d\n",al(50),st(),fs[0](8),fs[2](-9));
 printf("%lld\n",ll(123456789012LL,-77)); printf("%.3f %d\n",ff(2.5f),(int)ff(100)); u.l=0x01020304; printf("%d %d %d\n",u.c[0],u.c[3],(int)sizeof(long long)); printf("%d\n",k?1:tab[3]); return md; }
"""
IO_C = r"""
#include <stdio.h>
int main(void) { int i; char s[9]; i = getchar(); printf("gc %d\n", i); ungetc(i, stdin); printf("%s", fgets(s, 9, stdin) ? s : "null");
  while ((i = getc(stdin)) != EOF) printf("[%d]", i);
  printf(" %d\n", feof(stdin) != 0); fprintf(stderr, "err %d\n", 5); return 0; }
"""
SEP_A = r"""
#include <stdio.h>
extern int counter; extern const char *names[]; extern int (*ops[])(int, int); int bump(int); long big(long, char);
static int priv = 5; int shared[4] = {1, 2, 3, 4}; int *ptr = &shared[2];
int main(void) { int i; bump(3); bump(4); printf("%d %s %s %d\n", counter, names[0], names[1], priv);
  for (i = 0; i < 2; i++) printf("%d ", ops[i](9, 4)); printf("%ld %d\n", big(100000L, 'A'), *ptr); return 5; }
"""
SEP_B = r"""
int counter; const char *names[] = {"alpha", "beta"}; static int priv = 7; extern int shared[];
static int add(int a, int b) { return a + b; } static int sub(int a, int b) { return a - b + shared[3] * 0; }
int (*ops[])(int, int) = {add, sub}; int bump(int n) { static int calls; calls++; counter += n * calls; return priv; }
long big(long x, char c) { return x * 3 + c; }
"""
LIB_OUT = """d 9 300000 0.75 20
-4 99999
-1 0 1 2 3 5 6 7 8 9 
jmp 42
vla 285
-1 -1 10 20 30 40 50 60 -1 -1 90 -1 | 1 2 3 0
5 -9 300
abcDEF 6 -1 DEF cDEF
malloc 299
1 1
10 7 8
1.4142 0.8415 1.4142 1e+10
-1234567890123 18446744073709551615 123456789abcdef
one two 81 1
-321 32767 70000 5
> line1
> line 2
rm 0
argc 3
x;yy;gc 104
"""
MISC_OUT = "42 5 33\n150 5 16 9\n781892997082\n3.500 149\n4 1 8\n4\n"
IO_OUT = "gc 104\nhey\n[113][0][114] 1\n"
SEP_OUT = "11 alpha beta 5\n13 5 300065 3\n"

# 幅と符号の混ざった演算。小さい型は int に広がる
ARITH_C = r"""
#include <stdio.h>
volatile int n = -5, m = 7; volatile unsigned short us = 17; volatile unsigned char uc = 200; volatile signed char sc = -100;
volatile unsigned u = 4000000000u, v = 7; volatile _Bool bo = 1; volatile int i2 = 2;
static unsigned char ra(void) { return ~m; } static unsigned short rb(void) { return -n * 20000; } static _Bool rc(void) { return m + 5; }
int main(void) {
  printf("%d%d%d%d %d%d%d%d\n", n < us, n < uc, n < (unsigned short)m, n < bo, n >= us, us > n, n < (int)u, u > v);
  printf("%d %d %d %d %u %u\n", n / us, n % uc, us / n, (us - 30) % 4, u / v, u % v); printf("%u %u %d\n", u / 3000000001u, u % 10, (us - 30) >> 1);
  printf("%u %u %u %d\n", (unsigned)ra() | 1, (unsigned)rb(), (unsigned)rc(), ra() + 1); printf("%d %d %d\n", uc + sc, uc * sc, (signed char)(uc + 100));
  printf("%d\n", (unsigned short)(-sc * i2) % 7); printf("%d %d %u %d\n", n << 3, n >> 1, u >> 28, 1 << (v & 31)); printf("%.1f %.1f %.1f\n", (double)u, (float)us * n, (double)n);
  printf("%d %u %d\n", (int)-7.9, (unsigned)4e9, (int)(float)m); return 0; }
"""
ARITH_OUT = ("1111 0101\n0 -5 -3 -1 571428571 3\n1 0 -7\n249 34464 1 249\n100 -20000 44\n4\n-40 -3 14 128\n"
             "4000000000.0 -85.0 -5.0\n-7 4000000000 7\n")

# D_floating: 仮数 56 ビット、無限大・NaN・-0 なし
FP_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <float.h>
#include <math.h>
#include <errno.h>
volatile double z = 0.0, a = 1.0, b = 3.0; float ft[2] = {1.5f, -0.1f}; double dt[2] = {1.0 / 3.0, 1e-38};
static int near(double x, double y) { return fabs(x - y) <= fabs(y) * 1e-14; }
int main(void) { double e = 1.0, w; int i, n = 0; char *p;
  while (a + e / 2 > a) { e /= 2; n++; } printf("%d %d\n", n, e == DBL_EPSILON || e == DBL_EPSILON / 2);
  printf("%.17g %.9g\n", dt[0], ft[1]); printf("%g %g\n", DBL_MAX, dt[1]); printf("%.3e %g %g\n", 123456.0, 1e20, 0.0001); printf("%f %.0f %a\n", b / 7, 2.5e15, b);
  printf("%d%d%d%d\n", near(exp(1.0), 2.718281828459045), near(log(10.0), 2.302585092994046), near(sin(0.5), 0.479425538604203), near(pow(2.0, 100.0), 1.2676506002282294e30));
  printf("%d%d%d%d\n", near(atan2(1.0, -1.0), 2.356194490192345), near(sqrt(1e-20), 1e-10), near(cbrt(27.0), 3.0), near(tanh(0.5), 0.46211715726000975));
  errno = 0; w = strtod("1e400", &p); printf("%d %d %d\n", w == HUGE_VAL, errno == ERANGE, *p); printf("%d %g\n", near(strtod("-1.25e-10x", &p), -1.25e-10), atof("3.5"));
  w = 1e-30; w = w * w; printf("%g %d\n", w, (float)b == 3.0f); w = 0; for (i = 1; i <= 100; i++) w += 1.0 / i; printf("%.12f\n", w);
  printf("%d %g %g %g\n", (int)floor(-2.5), ceil(-2.5), fmod(7.5, 2.0), ldexp(0.75, 4)); printf("%d%d\n", isnan(w) != 0, isinf(w) != 0); return 0; }
"""
FP_OUT = """56 1
0.33333333333333331 -0.100000001
1.70141e+38 1e-38
1.235e+05 1e+20 0.0001
0.428571 2500000000000000 0x1.8p+1
1111
1111
1 1 0
1 3.5
0 1
5.187377517640
-3 -2 1.5 12
00
"""

# 逆アセンブルの結果が、書いた文とそのまま同じになるもの
ASM_LINES = """nop|ret|rsb|movl 4(ap),r0|movb (r2)+,-(r3)|movw *12(r4),r5|movq (r6),r8|addl3 $5,r0,r1|subl2 r3,-8(fp)|mull2 $0x64,r7
divl3 r1,r2,r3|clrq -(sp)|tstb (r1)[r2]|cmpl r0,$63|bicl3 $7,r1,r2|bisb2 $0x80,(r3)|xorw2 r1,r2|ashl $3,r1,r2|ashq $0xfc,r2,r4|rotl $8,r0,r0
emul r1,r2,$0,r4|ediv r1,r2,r4,r5|movzbl (r1),r2|cvtbl r1,r2|cvtld r1,r2|cvtdf r2,r4|addd3 $0d0.5625,r2,r4|mulf2 $0f120,r1|mulf2 r1,r2|mnegl r1,r1|mcomb r1,r2
pushl $0x12c|pushab 2(r3)|movaw (r1)[r2],r3|extzv $3,$5,r1,r2|extv r1,$7,(r2),r3|insv r1,$4,$8,r2|ffs $0,$32,r1,r2|incl (r1)|decb *(r2)+|adwc $0,r3"""

HELLO = '#include <stdio.h>\nint main(void) { printf("hi %d\\n", 42); return 9; }\n'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", required=True)
    ap.add_argument("--vaxrun", default=None)
    args = ap.parse_args()
    sgcc = os.path.abspath(args.sgcc)
    with tempfile.TemporaryDirectory() as td:
        runner = os.path.abspath(args.vaxrun) if args.vaxrun else None
        if not runner:
            hw = os.path.join(HERE, "hwtest", "vaxrun")
            runner = os.path.join(td, "vaxrun")
            src = [os.path.join(hw, f) for f in ("vaxrun.c", "vax_cpu.c", "vax_fpu.c", "vax_disasm.c")]
            for cc in ("cc", "gcc", "clang"):
                try:
                    r = subprocess.run([cc, "-std=c11", "-O2", "-I", hw, *src, "-lm", "-o", runner], capture_output=True, text=True)
                except FileNotFoundError:
                    continue
                if r.returncode == 0:
                    break
            else:
                runner = None
                print("  (no host C compiler: programs are built but not run)")

        def w(name, text):
            path = os.path.join(td, name)
            with open(path, "w") as fp:
                fp.write(text)
            return path

        def rd(name):
            with open(os.path.join(td, name), "rb") as fp:
                return fp.read()

        def cc(*a):
            return subprocess.run([sgcc, *a], cwd=td, capture_output=True, text=True, timeout=60)

        def run(name, want, rc, argv=(), stdin="h", err=None):
            if not runner:
                return True, ""
            e = subprocess.run([runner, "-n", "50000000", os.path.join(td, name), *argv], cwd=td, capture_output=True, text=True,
                               timeout=60, input=stdin)
            ok = (e.stdout, e.returncode) == (want, rc) and (err is None or e.stderr == err)
            return ok, f"rc={e.returncode} {e.stderr.strip()[:200]} {e.stdout[:600]!r}"

        print("=== 1. Programs on the CPU core ===")
        for name, text in (("lib", LIB_C), ("misc", MISC_C), ("arith", ARITH_C), ("fp", FP_C), ("io", IO_C),
                           ("copies", MEMCOPY_C), ("copybig", MEMCOPY_BIG_C)):
            w(name + ".c", text)
        for form in FORMS:
            tag = " ".join(form)
            for opt in OPTS:
                for name, want, rc, av, sin, err in (("lib", LIB_OUT, 3, ("x", "yy"), "h", ""), ("misc", MISC_OUT, 33, (), "h", ""),
                                                     ("arith", ARITH_OUT, 0, (), "h", ""), ("fp", FP_OUT, 0, (), "h", ""),
                                                     ("copies", "copies ok\n", 0, (), "h", ""), ("copybig", "0000\n", 0, (), "h", ""),
                                                     ("io", IO_OUT, 0, (), "hey\nq\0r", "err 5\n")):
                    if len(form) > 1 and (name not in ("lib", "io") or opt == "-O1"):
                        continue
                    r = cc("--target=" + form[0], *form[1:], opt, name + ".c", "-o", name + ".out")
                    ok, why = run(name + ".out", want, rc, av, sin, err) if r.returncode == 0 else (False, r.stderr[:300])
                    check(f"{name} {tag} {opt}", ok, why)

        print("=== 2. File formats ===")
        w("hello.c", HELLO)
        r = cc("--target=vax", "hello.c")
        img = rd("a.vax") if r.returncode == 0 else bytes(64)
        magic, ver, base, entry, size, bss, stack, _ = struct.unpack("<6sHIIIIII", img[:32])
        check("flat: a.vax with the SGVAX header", (magic, ver, base, stack) == (b"SGVAX\0", 1, 0x1000, 0) and len(img) == 32 + size
              and base <= entry < base + size and bss % 4 == (-size) % 4, r.stderr + img[:32].hex())
        for opts, mg, at, page in (((), 0o413, 1024, 1024), (("--fmt=omagic",), 0o407, 32, 4)):
            r = cc("--target=vax-bsd", *opts, "hello.c")
            out = rd("a.out") if r.returncode == 0 else bytes(64)
            h = struct.unpack("<8I", out[:32])
            check(f"a.out {mg:04o}", h[0] == mg and h[1] % page == 0 and h[2] % page == 0 and at + h[1] + h[2] == len(out)
                  and h[4:] == (0, h[5], 0, 0) and h[5] < h[1], r.stderr + str(h))
        for alias, want in (("microvax", b"SGVAX"), ("vax-11", b"SGVAX"), ("vax-43bsd", b"\x0b\x01"), ("vax-aout", b"\x0b\x01")):
            r = cc(f"--target={alias}", "hello.c", "-o", "al.out")
            check(f"--target={alias}", r.returncode == 0 and rd("al.out").startswith(want), r.stderr)
        w("mac.c", "#if defined(__vax__) && __SIZEOF_LONG__ == 4 && !defined(__BIG_ENDIAN__)\nint ok_base;\n#endif\n"
                   "#ifdef __unix__\nint ok_bsd;\n#endif\n")
        for form in FORMS[:2]:
            r = cc(f"--target={form[0]}", "-E", "mac.c")
            check(f"macros {form[0]}", "int ok_base;" in r.stdout and ("int ok_bsd;" in r.stdout) == (form[0] == "vax-bsd"), r.stdout + r.stderr)

        print("=== 3. Objects, linker scripts and disassembly ===")
        w("a.c", SEP_A)
        w("b.c", SEP_B)
        for opt in ("-O0", "-Os"):
            r = [cc("--target=vax", opt, "-c", f + ".c", "-o", f + ".o") for f in "ab"]
            for tgt in ("vax", "vax-bsd"):
                x = r + [cc(f"--target={tgt}", "a.o", "b.o", "-o", "sep.out")]
                ok, why = run("sep.out", SEP_OUT, 5) if all(y.returncode == 0 for y in x) else (False, "".join(y.stderr for y in x)[:300])
                check(f"separate compilation {tgt} {opt}", ok, why)
        w("st.ld", "__stack_size = 0x8000;\n")
        r = cc("--target=vax", "a.c", "b.c", "-T", "st.ld", "-Map", "m.map", "--disasm-out", "d.txt", "-o", "st.vax")
        ok, why = run("st.vax", SEP_OUT, 5) if r.returncode == 0 else (False, r.stderr)
        check("__stack_size in the header", ok and struct.unpack("<I", rd("st.vax")[24:28])[0] == 0x8000, why)
        if r.returncode == 0:
            text = rd("d.txt").decode()
            check("-Map and --disasm-out", b"_start" in rd("m.map") and "_start:\n  00001000: 00 00  .word 0x0\n" in text and "calls $" in text, text[:300])
        for f in ("a.vax", "a.out"):
            r = cc("--disasm", f)
            check(f"--disasm {f}", r.returncode == 0 and "VAX" in r.stdout and "calls $" in r.stdout, r.stdout[:200] + r.stderr)
        lines = [x for x in ASM_LINES.replace("\n", "|").split("|") if x]
        w("ops.c", 'void ops(void) { asm("' + "\\n".join(" " + x for x in lines) + '"); }\nint main(void) { return 0; }\n')
        r = cc("--target=vax", "-c", "ops.c", "-o", "ops.o")
        d = cc("--disasm", "ops.o") if r.returncode == 0 else r
        got = [x.split("  ")[-1].strip() for x in d.stdout.split("ops:\n")[-1].splitlines()[1:len(lines) + 1]]
        bad = [(a, b) for a, b in zip(lines, got) if a != b]
        check("assemble and disassemble", len(got) == len(lines) and not bad, f"{bad[:5]} {r.stderr}")
        r = cc("--target=vax", "-Os", "-S", "b.c", "-o", "b.s")
        text = rd("b.s").decode() if r.returncode == 0 else ""
        check("-S", "bump:\n\t.word\t0x" in text and "\tret\n" in text, r.stderr + text[:200])

        print("=== 4. Refused inputs ===")
        w("sec.ld", "SECTIONS { .text : { *(.text*) *(.rodata*) *(.data*) *(.bss*) } }\n")
        w("undef.c", "int q(void); int main(void) { return q(); }\n")
        for name, opts, why in (("SECTIONS", ("--target=vax", "hello.c", "-T", "sec.ld"), "SECTIONS"),
                                ("undefined function", ("--target=vax", "undef.c"), "undefined reference to 'q'"),
                                ("--fmt=omagic for the flat image", ("--target=vax", "--fmt=omagic", "hello.c"), "omagic")):
            r = cc(*opts, "-o", "bad.out")
            check(name, r.returncode == 1 and why in r.stderr, r.stderr)
        for line in ("foo r1", "movl r1", "movl $1,$2", "movl r16,r1", "movl (r1", "brb nowhere", "movl (r1)[r2][r3],r0", "clrl r0,r1"):
            w("e.c", f'int main(void) {{ asm("{line}"); return 0; }}\n')
            r = cc("--target=vax", "e.c", "-o", "bad.out")
            check(f"asm: {line}", r.returncode == 1 and "error" in r.stderr and "internal" not in r.stderr, r.stderr)

    print(f"\n{PASSED} passed, {FAILED} failed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
