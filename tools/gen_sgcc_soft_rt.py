#!/usr/bin/env python3
"""sgcc に埋め込むソフト浮動小数点ランタイムの C 文字列を生成する。
使い方: python3 scripts/gen_sgcc_soft_rt.py
入力: apps/sgcc/sgcc_soft_core.c / sgcc_soft_lib.c / sgcc_soft_stdio.c
出力: apps/sgcc/sgcc_soft_rt.inc / sgcc_soft_lib.inc / sgcc_soft_stdio.inc
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
GEN = [
    ("sgcc_soft_core.c", "sgcc_soft_rt.inc", "sgcc_soft_rt_src"),
    ("sgcc_soft_lib.c", "sgcc_soft_lib.inc", "sgcc_soft_lib_src"),
    ("sgcc_soft_stdio.c", "sgcc_soft_stdio.inc", "sgcc_soft_stdio_src"),
]


def format_byte_array(src):
    data = src.encode("utf-8") + b"\x00"
    lines = []
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        lines.append("    " + ",".join("(char)0x%02x" % b for b in chunk) + ",")
    return "{\n" + "\n".join(lines) + "\n}"


def emit(src_name, out_name, var_name):
    in_path = os.path.join(ROOT, "src", src_name)
    out_path = os.path.join(ROOT, "src", out_name)
    with open(in_path, encoding="utf-8") as f:
        src = f.read()
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("/* 自動生成: tools/gen_sgcc_soft_rt.py が %s から作る。直接編集しない。 */\n" % src_name)
        f.write("static const char %s[] = %s;\n" % (var_name, format_byte_array(src)))
    print("wrote", out_path, len(src), "bytes")


def main():
    for a in GEN:
        emit(*a)


if __name__ == "__main__":
    main()
