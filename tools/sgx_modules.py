#!/usr/bin/env python3
"""sgnano 版の sgcc を、常駐の像（sgcc.sgx）と、要るときだけ読む部品（sgcc.ovl）に分ける（2027-01-02）。

  sgx_modules.py ld <sdk の sgx.ld> <out.ld>             リンカの台本を作る
  sgx_modules.py pack <sgcc.elf> <sgcc.sgx> <sgcc.ovl>   結んだあとに分ける（sgcc.sgx は書き直す）

- 1 つのプログラムとして 1 回で結ぶ。部品は読み込まない節（INFO）として常駐の像の後ろの番地に置くので、SDK の
  sgx_link.py は常駐の分だけで像を作る。
- 部品から常駐へは、そのまま関数を呼び、変数を読める。常駐から部品へは「ポインタの入った変数」だけ（BACK_OK）。
  それ以外の参照、部品から別の部品への参照があれば、ここで止める。
- 読み込む側は src/sgcc_mod.c。形式はそのファイルの頭に書いてある。
"""
import bisect, os, re, struct, sys, zlib

SRC = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src")
MOD_BASE = 0x00400000           # 部品を結ぶ番地の初め（常駐は 0 から。BL の届く 16MB の中）
MARK = 0xE5C00000               # sgcc_mod.c と同じ
HDR_IMAGE_SIZE, HDR_RELOC_COUNT = 16, 68  # sgx_header_t の位置（sdk/sgx/sgx_link.py と同じ）

# 部品の名前 -> オブジェクト。ヘッダと実行時のソースは header_modules() が足す
BACKENDS = {
    "m33": ["target_m33"], "x86": ["target_x86"], "i386": ["target_i386"], "x86_64": ["target_x86_64"],
    "6502": ["target_6502"], "z80": ["target_z80"], "68000": ["target_68000"], "6809": ["target_6809"],
    "vax": ["target_vax"], "cray1": ["target_cray1", "cray1_asm"], "agc": ["target_agc"],
    "s370": ["target_s370"], "hitac10": ["target_hitac10"], "disasm": ["fdisasm"],
}
SOFT = {"rt_core": "sgcc_soft_rt_src", "rt_math": "sgcc_soft_lib_src", "rt_stdio": "sgcc_soft_stdio_src"}
# 部品を指してよい常駐の変数・関数（名前の初め）
BACK_OK = ("g_sgcc_", "k_builtin_headers", "k_rt_srcs", "k_mod_", "sgcc_i386_get_rt_hook", "sgcc_x86_64_get_rt_hook",
           "sgcc_m6809_get_rt_hook", "sgcc_vax_get_rt_hook")
BACK_DATA_OK = ("k_rt_srcs", "g_sgcc_os360_src")   # 関数でないもの（文字列）を指してよい変数

R_ABS32, R_REL32, R_CALL, R_JUMP24, R_TARGET1 = 2, 3, 10, 30, 38


def header_modules():
    with open(os.path.join(SRC, "sgcc_pp.c"), encoding="utf-8") as f:
        fns = re.findall(r"^static const char \*hdr_(\w+)\(", f.read(), re.M)
    if len(fns) < 20:
        sys.exit("sgx_modules: built-in headers were not found in sgcc_pp.c")
    return fns


def make_ld(base, out):
    with open(base, encoding="utf-8") as f:
        t = f.read()
    mods = []
    for name, objs in BACKENDS.items():
        mods.append((name, ["*%s.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)" % o for o in objs]))
    for name, sym in SOFT.items():
        mods.append((name, ["*sgcc_soft.c.obj(.rodata.%s)" % sym]))
    for h in header_modules():
        pats = [".text.hdr_%s" % h, ".rodata.hdr_%s" % h, ".rodata.hdr_%s.*" % h]
        if h == "iconv":
            pats.append(".rodata.sgcc_builtin_iconv_h")
        mods.append(("h_" + h, ["*sgcc_pp.c.obj(%s)" % " ".join(pats)]))
    s = []
    addr = "0x%x" % MOD_BASE
    for name, pats in mods:
        s.append("    .mod_%s %s (INFO) : {\n        %s\n        . = ALIGN(4);\n    }" % (name, addr, "\n        ".join(pats)))
        addr = "((ADDR(.mod_%s) + SIZEOF(.mod_%s) + 15) & ~15)" % (name, name)
    mark = "    .text : {"
    if t.count(mark) != 1:
        sys.exit("sgx_modules: unexpected linker script")
    with open(out, "w", encoding="utf-8") as f:
        f.write(t.replace(mark, "\n".join(s) + "\n" + mark))


class Elf:
    def __init__(self, path):
        with open(path, "rb") as f:
            self.d = d = f.read()
        shoff, = struct.unpack_from("<I", d, 32)
        entsz, num, strndx = struct.unpack_from("<HHH", d, 46)
        keys = ("name", "type", "flags", "addr", "off", "size", "link", "info", "align", "ent")
        self.secs = [dict(zip(keys, struct.unpack_from("<10I", d, shoff + i * entsz))) for i in range(num)]
        for s in self.secs:
            s["name"] = self.cstr(self.secs[strndx]["off"] + s["name"])
        st = next(s for s in self.secs if s["type"] == 2)
        self.syms = []
        for i in range(st["size"] // 16):
            n, v, sz, info, _, shn = struct.unpack_from("<IIIBBH", d, st["off"] + i * 16)
            self.syms.append((self.cstr(self.secs[st["link"]]["off"] + n), v, sz, info & 15, shn))
        # 節ごとに、番地から名前を引く表（関数と変数だけ）
        self.by = {}
        for nm, v, sz, typ, shn in self.syms:
            if typ in (1, 2) and sz:
                self.by.setdefault(shn, []).append((v & ~1 if typ == 2 else v, sz, typ, nm))
        for l in self.by.values():
            l.sort()

    def cstr(self, o):
        return self.d[o:self.d.index(b"\0", o)].decode()

    def at(self, shn, addr):        # (名前, 関数か)
        l = self.by.get(shn, [])
        i = bisect.bisect_right(l, (addr, 1 << 40)) - 1
        if i >= 0 and l[i][0] <= addr < l[i][0] + l[i][1]:
            return l[i][3], l[i][2] == 2
        return "?", False


def pack(elf_path, sgx_path, ovl_path):
    e = Elf(elf_path)
    mod_of = {i: s["name"][5:] for i, s in enumerate(e.secs) if s["name"].startswith(".mod_") and s["type"] == 1 and s["size"]}
    if not mod_of:
        sys.exit("sgx_modules: no modules in " + elf_path)
    index = {shn: k for k, shn in enumerate(mod_of)}
    fix = {shn: dict(inn=set(), res=set(), call=set(), back=[]) for shn in mod_of}
    errs = set()
    with open(sgx_path, "rb") as f:
        sgx = bytearray(f.read())
    image_size, = struct.unpack_from("<I", sgx, HDR_IMAGE_SIZE)
    nrel, = struct.unpack_from("<I", sgx, HDR_RELOC_COUNT)
    relocs = set(struct.unpack_from("<%dI" % nrel, sgx, image_size))

    for rs in e.secs:
        if rs["type"] != 9:
            continue
        p_shn = rs["info"]
        ps = e.secs[p_shn]
        p_mod = p_shn in mod_of
        if not p_mod and not (ps["flags"] & 2):
            continue                                    # デバッグ情報
        for k in range(rs["size"] // 8):
            at, info = struct.unpack_from("<II", e.d, rs["off"] + k * 8)
            typ, (sname, sval, _, _, s_shn) = info & 255, e.syms[info >> 8]
            s_mod = s_shn in mod_of
            if not p_mod and not s_mod:
                continue
            where = lambda: "%s (%s)" % (e.at(p_shn, at)[0], ps["name"])
            if typ in (R_ABS32, R_TARGET1):
                if s_shn in (0, 0xFFF1):
                    continue
                if p_mod:
                    if s_mod and s_shn != p_shn:
                        errs.add("%s refers to %s in module %s" % (where(), sname, mod_of[s_shn]))
                    fix[p_shn]["inn" if s_mod else "res"].add(at - ps["addr"])
                    if at & 3:
                        errs.add("unaligned word in " + where())
                    continue
                val, = struct.unpack_from("<I", sgx, at)
                owner = e.at(p_shn, at)[0]
                target, is_fn = e.at(s_shn, val & ~1)
                if not owner.startswith(BACK_OK) or not (is_fn or owner.startswith(BACK_DATA_OK)):
                    errs.add("%s holds the address of %s in module %s" % (where(), target if target != "?" else "data", mod_of[s_shn]))
                    continue
                fix[s_shn]["back"].append((at, val))
                relocs.discard(at)
                struct.pack_into("<I", sgx, at, MARK | index[s_shn])
            elif typ in (R_CALL, R_JUMP24):
                if p_mod and s_shn == p_shn:
                    continue
                if not p_mod or s_mod:
                    errs.add("%s calls %s in module %s" % (where(), sname, mod_of.get(s_shn)))
                elif s_shn != 0:                        # 定まっていない弱い名前への呼び出しは nop
                    fix[p_shn]["call"].add(at - ps["addr"])
            elif p_mod and s_shn == p_shn:
                continue
            else:
                errs.add("relocation type %d from %s to %s" % (typ, where(), sname))
    if errs:
        sys.exit("sgx_modules: cannot split the program:\n  " + "\n  ".join(sorted(errs)))

    ent_size = 20 + 8 * 4
    table, body = b"", b""
    off = 16 + ent_size * len(mod_of)
    for shn, name in mod_of.items():
        s, x = e.secs[shn], fix[shn]
        img = e.d[s["off"]:s["off"] + s["size"]].rstrip(b"\0")
        # 直す語は像の中に無ければならない
        need = max([a + 4 for a in x["inn"] | x["res"] | x["call"]], default=0)
        img = img.ljust(max(need, (len(img) + 3) & ~3), b"\0")
        lists = [sorted(x["inn"]), sorted(x["res"]), sorted(x["call"])]
        blob = img + b"".join(struct.pack("<%dI" % len(l), *l) for l in lists)
        blob += b"".join(struct.pack("<II", *b) for b in sorted(x["back"]))
        if not x["back"]:
            sys.exit("sgx_modules: module %s is never used" % name)
        nm = name.encode()
        if len(nm) > 19:
            sys.exit("sgx_modules: module name is too long: " + name)
        table += nm.ljust(20, b"\0") + struct.pack("<8I", off + len(body), len(img), s["size"], s["addr"],
                                                 *[len(l) for l in lists], len(x["back"]))
        body += blob
    # 像と対の番号: どちらかの中身が変われば変わる
    id_sym = next((v for n, v, _, _, shn in e.syms if n == "sgcc_mod_id" and shn), None)
    if id_sym is None:
        sys.exit("sgx_modules: sgcc_mod_id is missing")
    rel = sorted(relocs)
    struct.pack_into("<I", sgx, HDR_RELOC_COUNT, len(rel))
    image = sgx[:image_size]
    mod_id = (zlib.crc32(table + body, zlib.crc32(bytes(image))) & 0xFFFFFFFF) or 1
    struct.pack_into("<I", image, id_sym, mod_id)
    with open(sgx_path, "wb") as f:
        f.write(image + struct.pack("<%dI" % len(rel), *rel))
    with open(ovl_path, "wb") as f:
        f.write(b"SGCO" + struct.pack("<3I", 1, mod_id, len(mod_of)) + table + body)
    big = sorted(((e.secs[i]["size"], n) for i, n in mod_of.items()), reverse=True)
    print("sgx_modules: resident %d bytes; %d modules, %d bytes (largest: %s)" % (
        image_size, len(mod_of), 16 + len(table) + len(body), ", ".join("%s %d" % (n, z) for z, n in big[:3])))


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "ld":
        make_ld(*sys.argv[2:])
    elif len(sys.argv) == 5 and sys.argv[1] == "pack":
        pack(*sys.argv[2:])
    else:
        sys.exit(__doc__)
