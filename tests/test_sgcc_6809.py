#!/usr/bin/env python3
"""MC6809 のテスト: 素の像（.689）と OS-9 モジュール（.os9）を作り、tests/hwtest/run_6809 で動かす"""
import argparse
import os
import subprocess
import sys
import tempfile

from memcopy_src import MEMCOPY_C

HERE = os.path.dirname(os.path.abspath(__file__))
TARGETS = ("6809", "6809-os9")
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
LIB_OUT = """d 9 300000 0.75 15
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
"""
LIB_END = {"6809": "rm -1\nargc 1\ngc 104\n", "6809-os9": "> line1\n> line 2\nrm 0\nargc 3\nx;yy;gc 104\n"}

MISC_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int g=7; unsigned char tab[4]={1,2,3,4};
#ifdef __OS9__
#define ARG "4,S"   /* 入口で U だけ積む（Y はデータの先頭を指したまま） */
#else
#define ARG "6,S"   /* 入口で Y と U を積む */
#endif
int dbl(int x){ asm("LDD " ARG "\n ASLB\n ROLA\n STD g"); return g; }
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
MISC_OUT = "42 5 33\n150 5 16 9\n781892997082\n3.500 149\n1 4 8\n4\n"

IO_C = r"""
#include <stdio.h>
int main(void) { int i; char s[9]; i = getchar(); printf("gc %d\n", i); ungetc(i, stdin); printf("%s", fgets(s, 9, stdin) ? s : "null");
  while ((i = getc(stdin)) != EOF) printf("[%d]", i);
  printf(" %d\n", feof(stdin) != 0); fprintf(stderr, "err %d\n", 5); return 0; }
"""
IO_OUT = "gc 104\nhey\n[113][0][114] 1\n"

# 演算の型・幅・符号の組み合わせ。答えは 16 ビットの int で計算したもの
ARITH_C = r"""
#include <stdio.h>
volatile int m7 = -7, p3 = 3, z = 0, big = 30000; volatile unsigned u9 = 65529u; volatile long lm = -100000L; volatile unsigned long ul = 4000000000UL;
volatile unsigned char uc = 200; volatile signed char sc = -100; volatile char c = 65;
int main(void) {
  printf("%d %d %d %d\n", m7 / p3, m7 % p3, m7 >> 1, m7 << 3); printf("%u %u %u\n", u9 / 7u, u9 % 7u, u9 >> 3);
  printf("%ld %ld %ld %ld\n", lm / 7, lm % 7, lm >> 4, lm * 3); printf("%lu %lu %lu\n", ul / 10, ul % 10, ul >> 17);
  printf("%d %d %d %d\n", uc + sc, uc * sc, sc >> 2, uc >> 2); printf("%d %d\n", (int)(unsigned char)(uc + 100), (signed char)(sc - 100));
  printf("%d %d %d %d\n", m7 < 3, u9 < 3u, lm < 0, ul > 5); printf("%d\n", (big + big) < 0); printf("%ld\n", (long)big * big);
  printf("%d %d %d\n", (int)0x1234 & 0xFF0, 0x1234 | 0xF, 0x1234 ^ 0xFFFF); printf("%d %d\n", c == 'A', !z && p3); return m7 & 0x7F; }
"""
ARITH_OUT = ("-2 -1 -4 -56\n9361 2 8191\n-14285 -5 -6250 -300000\n400000000 0 30517\n100 -20000 -25 50\n"
             "44 56\n1 0 1 1\n1\n900000000\n560 4671 -4661\n1 1\n")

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
SEP_OUT = "11 alpha beta 5\n13 5 300065 3\n"

# 逆アセンブルの結果が、書いた文とそのまま同じになるもの
ASM_LINES = """NOP|MUL|DAA|SEX|ABX|RTS|COMA|NEGB|TSTA|ASLB|RORA|LDA #$12|LDB <$40|LDX $1234|LDY #$5678|LDS ,S|LDU [$2000]
STA ,X+|STB ,Y++|STD ,--U|LDA ,-S|LDD 5,S|LDD -16,X|LDD -17,X|LDD $012C,Y|LDA A,X|LDA B,Y|STD D,U|LDX [,S]|LDX [2,S]|JSR [,X]
LEAX 1,X|LEAY -1,Y|LEAS 20,S|LEAU 2,U|CMPX #$0005|CMPY ,X|CMPU #$0100|CMPS 4,X|CMPD #$1000|ADDD #$0001|SUBD ,X
PSHS A,B,X,Y,U,PC|PULS CC,DP,PC|PSHU D|TFR D,X|EXG A,B|TFR A,DP|ORCC #$50|ANDCC #$AF|CWAI #$EF|SYNC|SWI|SWI3|RTI"""

HELLO = '#include <stdio.h>\nint main(void) { printf("hi %d\\n", 42); return 9; }\n'


def crc24(data):
    crc = 0xFFFFFF
    for byte in data:
        crc ^= byte << 16
        for _ in range(8):
            crc = ((crc << 1) ^ 0x800063 if crc & 0x800000 else crc << 1) & 0xFFFFFF
    return crc


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sgcc", required=True)
    ap.add_argument("--run-6809", default=None)
    args = ap.parse_args()
    sgcc = os.path.abspath(args.sgcc)
    with tempfile.TemporaryDirectory() as td:
        runner = os.path.abspath(args.run_6809) if args.run_6809 else None
        if not runner:
            hw = os.path.join(HERE, "hwtest")
            runner = os.path.join(td, "run_6809")
            for cc in ("cc", "gcc", "clang"):
                try:
                    r = subprocess.run([cc, "-O2", os.path.join(hw, "run_6809.c"), os.path.join(hw, "cpu6809.c"), "-o", runner],
                                       capture_output=True, text=True)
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

        def cc(*a):
            return subprocess.run([sgcc, *a], cwd=td, capture_output=True, text=True, timeout=60)

        def run(name, want, rc, *pre, argv=(), stdin="h"):
            if not runner:
                return True, ""
            e = subprocess.run([runner, *pre, os.path.join(td, name), *argv], cwd=td, capture_output=True, text=True,
                               timeout=60, input=stdin)
            return (e.stdout, e.returncode) == (want, rc), f"rc={e.returncode} {e.stderr.strip()[:200]} {e.stdout[:400]!r}"

        print("=== 1. Programs on the CPU core ===")
        w("lib.c", LIB_C)
        w("misc.c", MISC_C)
        w("arith.c", ARITH_C)
        w("copies.c", MEMCOPY_C)
        for tgt in TARGETS:
            ext = ".os9" if tgt == "6809-os9" else ".689"
            argv = ("x", "yy") if ext == ".os9" else ()
            for opt in OPTS:
                for name, want, rc, av in (("lib", LIB_OUT + LIB_END[tgt], 3, argv), ("misc", MISC_OUT, 33, ()),
                                           ("arith", ARITH_OUT, 121, ()),
                                           ("copies", "copies ok\n", 0, ())):
                    r = cc(f"--target={tgt}", opt, name + ".c", "-o", name + ext)
                    ok, why = run(name + ext, want, rc, argv=av) if r.returncode == 0 else (False, r.stderr[:300])
                    check(f"{name} {tgt} {opt}", ok, why)
        w("io.c", IO_C)
        for tgt in TARGETS:
            for opt in ("-O0", "-Os"):
                r = cc(f"--target={tgt}", opt, "io.c", "-o", "io.out")
                ok, why = run("io.out", IO_OUT, 0, stdin="hey\nq\0r") if r.returncode == 0 else (False, r.stderr[:300])
                check(f"stdin and stderr {tgt} {opt}", ok and (not runner or why.startswith("rc=0 err 5 ")), why)
        # 置き場所を変えても動く（位置独立）
        for base, data in (("0x2000", "0xB000"), ("0x8100", "0x0100")):
            ok, why = run("arith.os9", ARITH_OUT, 121, "--base=" + base, "--data=" + data)
            check(f"OS-9 module at {base}, data at {data}", ok, why)

        print("=== 2. File formats ===")
        w("hello.c", HELLO)
        r = cc("--target=6809", "hello.c")
        img = open(os.path.join(td, "a.689"), "rb").read() if r.returncode == 0 else b""
        check("flat: a.689 with the SG6809 header", img[:1] == b"\x16" and img[3:10] == b"SG6809\x01"
              and int.from_bytes(img[1:3], "big") + 3 >= 0x10, r.stderr + img[:16].hex())
        r = cc("--target=6809-os9", "hello.c", "-o", "my-hello.os9")
        mod = open(os.path.join(td, "my-hello.os9"), "rb").read() if r.returncode == 0 else b""
        ok = len(mod) > 16 and mod[:2] == b"\x87\xcd" and int.from_bytes(mod[2:4], "big") == len(mod) and mod[6] == 0x11
        par = 0
        for x in mod[:9]:
            par ^= x
        check("OS-9: header, parity and CRC", ok and par == 0xFF and crc24(mod) == 0x800FE3, r.stderr + mod[:16].hex())
        nm = int.from_bytes(mod[4:6], "big") if ok else 0
        name = bytearray()
        while nm and nm < len(mod):
            name.append(mod[nm] & 0x7F)
            if mod[nm] & 0x80:
                break
            nm += 1
        check("OS-9: module name", name == b"my_hello", str(bytes(name)))
        for alias, want in (("mc6809", img[3:9]), ("m6809", img[3:9]), ("6809e", img[3:9]), ("os9-6809", b"\x87\xcd"), ("coco-os9", b"\x87\xcd")):
            r = cc(f"--target={alias}", "hello.c", "-o", "al.out")
            got = open(os.path.join(td, "al.out"), "rb").read(9) if r.returncode == 0 else b""
            check(f"--target={alias}", want and want in got, r.stderr)
        w("mac.c", "#if defined(__MC6809__) && __SIZEOF_INT__ == 2 && defined(__BIG_ENDIAN__)\nint ok_base;\n#endif\n"
                   "#ifdef __OS9__\nint ok_os9;\n#endif\n")
        for tgt in TARGETS:
            r = cc(f"--target={tgt}", "-E", "mac.c")
            check(f"macros {tgt}", "int ok_base;" in r.stdout and ("int ok_os9;" in r.stdout) == (tgt == "6809-os9"), r.stdout + r.stderr)

        print("=== 3. Objects, linker scripts and disassembly ===")
        w("a.c", SEP_A)
        w("b.c", SEP_B)
        for tgt in TARGETS:
            for opt in ("-O0", "-Os"):
                r = [cc(f"--target={tgt}", opt, "-c", f + ".c", "-o", f"{f}-{tgt}.o") for f in "ab"]
                r.append(cc(f"--target={tgt}", f"a-{tgt}.o", f"b-{tgt}.o", "-o", "sep.out"))
                ok, why = run("sep.out", SEP_OUT, 5) if all(x.returncode == 0 for x in r) else (False, "".join(x.stderr for x in r)[:300])
                check(f"separate compilation {tgt} {opt}", ok, why)
        w("ram.ld", "MEMORY { ram : ORIGIN = 0x4000, LENGTH = 0x2000 }\nPROVIDE(__io_base = 0xC000); __stack_top = ORIGIN(ram) + LENGTH(ram);\n"
                    "SECTIONS { .text : { *(.text.startup*) *(.text*) *(.rodata*) *(.data*) } > ram .bss : { *(.bss*) } > ram }\n")
        r = cc("--target=6809", "a.c", "b.c", "-T", "ram.ld", "-Map", "m.map", "--disasm-out", "d.txt", "-o", "ram.bin")
        ok, why = run("ram.bin", SEP_OUT, 5, "--org=0x4000", "--io=0xC000") if r.returncode == 0 else (False, r.stderr)
        check("flat with MEMORY / SECTIONS, __io_base and __stack_top", ok, why)
        if r.returncode == 0:
            check("-Map and --disasm-out", "_start" in open(os.path.join(td, "m.map")).read() and "LDS #$6000" in open(os.path.join(td, "d.txt")).read())
        w("st.ld", "__stack_size = 1000;\n")
        r = cc("--target=6809-os9", "a.c", "b.c", "-T", "st.ld", "-o", "s1.os9")
        r2 = cc("--target=6809-os9", "a.c", "b.c", "-o", "s2.os9")
        need = [int.from_bytes(open(os.path.join(td, f), "rb").read(13)[11:13], "big") for f in ("s1.os9", "s2.os9")] if r.returncode + r2.returncode == 0 else [0, 0]
        check("OS-9 __stack_size", need[1] - need[0] == 1048, f"{need} {r.stderr}")

        lines = [x for x in ASM_LINES.replace("\n", "|").split("|") if x]
        for tgt in TARGETS:
            w("ops.c", 'void ops(void) { asm("' + "\\n".join(" " + x for x in lines) + '"); }\nint main(void) { return 0; }\n')
            r = cc(f"--target={tgt}", "-c", "ops.c", "-o", "ops.o")
            d = cc("--disasm", "ops.o") if r.returncode == 0 else r
            got = [x.split("  ")[-1].strip() for x in d.stdout.split("ops:\n")[-1].splitlines()[1:len(lines) + 1]]
            want = [x.replace("PSHU D", "PSHU A,B") for x in lines]
            bad = [(a, b) for a, b in zip(want, got) if a != b]
            check(f"assemble and disassemble every addressing form {tgt}", len(got) == len(lines) and not bad, f"{bad[:5]} {r.stderr}")
        r = cc("--target=6809", "-S", "b.c", "-o", "b.s")
        check("-S", r.returncode == 0 and "__m09_mull" in open(os.path.join(td, "b.s")).read(), r.stderr)

        print("=== 4. Refused inputs ===")
        w("sec.ld", "SECTIONS { .text : { *(.text*) *(.rodata*) *(.data*) *(.bss*) } }\n")
        w("large.c", "char big[60000]; int main(void) { return big[1]; }\n")
        w("undef.c", "int q(void); int main(void) { return q(); }\n")
        for name, opts, why in (("SECTIONS for an OS-9 module", ("--target=6809-os9", "hello.c", "-T", "sec.ld"), "SECTIONS"),
                                ("variables run into the stack", ("--target=6809", "large.c"), "too large"),
                                ("undefined function", ("--target=6809", "undef.c"), "undefined reference to 'q'"),
                                ("mixed object formats", ("--target=6809", "a-6809.o", "b-6809-os9.o"), "mismatch")):
            r = cc(*opts, "-o", "bad.out")
            check(name, r.returncode == 1 and why in r.stderr, r.stderr)
        for line in ("FOO 1", "LDA #300", "LDX #70000", "LDA <256", "TFR D,A", "PSHS S", "STA #1", "LDA ,X+++", "LDA 5,PCR"):
            w("e.c", f'int main(void) {{ asm("{line}"); return 0; }}\n')
            r = cc("--target=6809", "e.c", "-o", "bad.out")
            check(f"asm: {line}", r.returncode == 1 and "asm:" in r.stderr, r.stderr)

    print(f"\n{PASSED} passed, {FAILED} failed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
