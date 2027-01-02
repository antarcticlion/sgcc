#!/usr/bin/env python3
"""sgcc.sgx と sgcc.ovl を QEMU（mps2-an505）で走らせ、ホスト版の sgcc と出力をバイト単位で比べる（2027-01-02）。

  test_sgx.py <sgcc.sgx> <ホスト版の sgcc> [名前の一部]

arm-none-eabi-gcc と qemu-system-arm を使う（QEMU 環境変数で場所を変えられる）。
"""
import concurrent.futures as cf, os, re, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
from test_sgcc_stdin import INPUT, STDIN_C  # noqa: E402

INC = os.path.join(HERE, "..", "..", "sdk", "sgx", "include")
QEMU = os.environ.get("QEMU", "qemu-system-arm")
SRC = {
    "a.c": '#include <stdio.h>\n#include <string.h>\n#include <stdlib.h>\nstatic int f(int n) { return n < 2 ? n : f(n - 1) + f(n - 2); }\n'
           'int main(void) { char b[16]; strcpy(b, "abc"); printf("%d %s\\n", f(10), b); return (int)strlen(b); }\n',
    "b.c": '#include <stdio.h>\n#include <math.h>\nint main(void) { double d = 2.0; long long q = 1LL << 40;\n'
           ' printf("%f %ld\\n", sqrt(d) * 3.5, (long)(q / 1000000)); return 0; }\n',
    "c.c": "int g[4] = {1, 2, 3, 4};\nint h(int x) { return g[x & 3] * 7 + (x >> 2); }\n",
    "d.c": "extern int h(int x);\nint main(void) { return h(5); }\n",
    "bad.c": "int main(void) { return x; }\n",
    "hdr.c": "".join("#include <%s>\n" % h for h in (
        "iconv.h stdio.h stdlib.h string.h stdint.h stdbool.h limits.h ctype.h assert.h stdarg.h math.h wchar.h errno.h "
        "float.h inttypes.h time.h signal.h setjmp.h locale.h fenv.h wctype.h complex.h tgmath.h").split()) + "int main(void) { return 0; }\n",
}


def jobs(host):
    out = subprocess.run([host, "--list-targets"], capture_output=True, text=True, check=True).stdout
    names = [l.split()[0] for l in out.splitlines() if l.split()]
    yield "version", [["--version"]]
    yield "targets", [["--list-targets"]]
    yield "error", [["bad.c", "-o", "x.out"], ["none.c"], ["a.c", "--target=none"]]
    yield "headers", [["hdr.c", "-o", "x.out"]]
    seen = set()
    for n in names:
        # i386 の仲間は生成器が同じなので、形式の違いだけ見る
        if re.match(r"(i[4-6]86|pentium|k6|ct386|ibm|cyrix|via|kaixian|athlon|prescott|k10|bobcat|bdver|nocona|core2|penryn|nehalem|westmere)", n) \
                and n not in ("pentium3", "prescott-pe", "athlon-xp-dos32", "k10"):
            continue
        if n in seen:
            continue
        seen.add(n)
        t = "--target=" + n
        yield n + ":a", [["a.c", t, "-o", "x.out"]]
        yield n + ":b", [["b.c", t, "-o", "x.out"]]
        yield n + ":obj", [["c.c", t, "-c", "-o", "c.o"], ["d.c", t, "-c", "-o", "d.o"], ["-d", "c.o"],
                           ["d.o", "c.o", t, "-o", "x.out", "--disasm-out", "x.lst"], ["-d", "x.out"]]


def main():
    sgx, host = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    only = sys.argv[3] if len(sys.argv) > 3 else ""
    top = tempfile.mkdtemp(prefix="sgxtest_")
    elf = os.path.join(top, "runner.elf")
    subprocess.run(["arm-none-eabi-gcc", "-mcpu=cortex-m33", "-mthumb", "-mfloat-abi=softfp", "-mfpu=fpv5-sp-d16", "-O2",
                    "-fno-builtin", "-I" + INC, "-nostartfiles", "--specs=nosys.specs", "-T", os.path.join(HERE, "runner.ld"),
                    os.path.join(HERE, "runner.c"), os.path.join(HERE, "runner_tab.c"), "-lm", "-o", elf],
                   check=True, stderr=subprocess.DEVNULL if only else None)

    def qemu(image, args, cwd):
        enc = ["arg=" + a.replace(",", ",,").replace(" ", "\x01") for a in [image] + args]
        r = subprocess.run([QEMU, "-machine", "mps2-an505", "-cpu", "cortex-m33", "-nographic", "-monitor", "none", "-serial",
                            "none", "-semihosting-config", ",".join(["enable=on", "target=native"] + enc), "-kernel", elf],
                           cwd=cwd, stdin=subprocess.DEVNULL, capture_output=True, timeout=120)
        return r.returncode, r.stdout, r.stderr

    def both(job):
        name, cmds = job
        res = []
        for on_host in (True, False):
            d = tempfile.mkdtemp(dir=top)
            for f, s in SRC.items():
                with open(os.path.join(d, f), "w") as o:
                    o.write(s)
            log = []
            for c in cmds:
                if on_host:
                    r = subprocess.run([host] + c, cwd=d, stdin=subprocess.DEVNULL, capture_output=True, timeout=60)
                    log.append((r.returncode, r.stdout, r.stderr))
                else:
                    log.append(qemu(sgx, c, d))
            files = {f: open(os.path.join(d, f), "rb").read() for f in sorted(os.listdir(d))}
            res.append((log, files))
        why = ["%s: %s != %s" % (" ".join(c), a, b) for c, a, b in zip(cmds, res[0][0], res[1][0]) if a != b]
        why += ["file " + f for f in sorted(set(res[0][1]) | set(res[1][1])) if res[0][1].get(f) != res[1][1].get(f)]
        return name, why

    ok = ng = 0
    with cf.ThreadPoolExecutor(os.cpu_count() or 2) as ex:
        for name, why in ex.map(both, [j for j in jobs(host) if only in j[0]]):
            ok, ng = ok + (not why), ng + bool(why)
            for w in why:
                print("NG %s: %s" % (name, w[:600]))
    # sgnano 向けのプログラムの標準入力と標準エラー
    d = tempfile.mkdtemp(dir=top)
    for f, s in (("t.c", STDIN_C), ("stdin.txt", INPUT.decode())):
        with open(os.path.join(d, f), "w") as o:
            o.write(s)
    for opt in ("-O0", "-Os"):
        subprocess.run([host, opt, "t.c", "-o", "t.sgx"], cwd=d, check=True, capture_output=True)
        rc, out, err = qemu(os.path.join(d, "t.sgx"), [], d)
        good = (rc, err) == (5, b"to stderr\n") and re.fullmatch(rb"line: first\nnumber: 42\neof \d+ 1 1\n", out) is not None
        ok, ng = ok + good, ng + (not good)
        if not good:
            print("NG stdin %s: %s %s %s" % (opt, rc, out[-300:], err[-300:]))
    # sgcc.ovl が無い・合わない・壊れているとき
    d = tempfile.mkdtemp(dir=top)
    with open(os.path.join(d, "a.c"), "w") as o:
        o.write(SRC["a.c"])
    image, ovl = os.path.join(d, "sgcc.sgx"), os.path.join(d, "sgcc.ovl")
    shutil.copy(sgx, image)
    with open(os.path.join(os.path.dirname(sgx), "sgcc.ovl"), "rb") as f:
        good = f.read()
    for data, text in ((None, b"cannot open"), (good[:8] + bytes([good[8] ^ 1]) + good[9:], b"does not match"),
                       (b"x" * 64, b"not a sgcc overlay"), (good[:len(good) // 2000], b"read error")):
        if data is not None:
            with open(ovl, "wb") as f:
                f.write(data)
        rc, out, err = qemu(image, ["a.c", "-o", "x.sgx"], d)
        good_end = rc == 1 and text in err and not os.path.exists(os.path.join(d, "x.sgx"))
        ok, ng = ok + good_end, ng + (not good_end)
        if not good_end:
            print("NG overlay (%s): %s %s" % (text.decode(), rc, err[-300:]))
    shutil.rmtree(top)
    print("%d OK / %d NG" % (ok, ng))
    sys.exit(1 if ng or not ok else 0)


if __name__ == "__main__":
    main()
