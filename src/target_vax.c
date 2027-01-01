// target_vax.c — VAX のバックエンド (MIT License)
// 出力は素の像（vax、先頭に "SGVAX" のヘッダー）と 4.3BSD の a.out（vax-bsd）
//
// 値の持ち方（int・long・ポインタは 32 ビット、リトルエンディアン）:
//   - 整数は型の幅のまま、float は F_floating、double は D_floating で、オペランドの形で扱う
//   - 構造体・配列・long long・複素数は、置き場の番地で扱う（計算は sgcc_soft が関数にする）
//   - 呼び出しは CALLS / RET。引数は 4(ap) から、戻り値は r0（double は r0・r1）
//   - r0〜r5 は式の途中の値、r6〜r11 は変数。r2〜r11 は入口マスクで呼ばれた側が守る
// 命令は MicroVAX II（78032 + 78132）がじかに行うものだけを使う。文字列命令は movc3 と movc5 だけ。
// アセンブラの書式は 4.3BSD の as と同じ（$ が即値、* が間接）。分岐の長さは自動で決める。
#include "sgcc.h"
#include "sgcc_link.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint16_t op; char nm[7]; char opr[13]; } vx_op_t;
static const vx_op_t k_vx_ops[] = {
#define V(op, nm, opr) {op, nm, opr},
#include "disasm/vax_ops.inc"
#undef V
};
enum { VX_NOPS = (int)(sizeof k_vx_ops / sizeof k_vx_ops[0]) };

// 生成器が名前で使う命令。大きさの違うものは + で選ぶ（vx_sz）
enum {
    O_RET = 0x04, O_RSB = 0x05, O_BSBB = 0x10, O_BRB = 0x11, O_BNEQ = 0x12, O_BEQL, O_BGTR, O_BLEQ, O_JSB, O_JMP,
    O_BGEQ, O_BLSS, O_BGTRU, O_BLEQU, O_BVC, O_BVS, O_BGEQU, O_BLSSU,
    O_MOVC3 = 0x28, O_MOVC5 = 0x2C, O_BSBW = 0x30, O_BRW = 0x31, O_CVTWL = 0x32, O_CVTWB = 0x33,
    O_MOVZWL = 0x3C, O_MOVAW = 0x3E, O_PUSHAW = 0x3F, O_CVTFD = 0x56, O_CVTDF = 0x76,
    O_ASHL = 0x78, O_EMUL = 0x7A, O_EDIV = 0x7B, O_CLRQ = 0x7C, O_MOVQ = 0x7D, O_MOVAQ = 0x7E, O_PUSHAQ = 0x7F,
    O_ADD2 = 0x80, O_ADD3, O_SUB2, O_SUB3, O_MUL2, O_MUL3, O_DIV2, O_DIV3, O_BIS2, O_BIS3, O_BIC2, O_BIC3,
    O_XOR2, O_XOR3, O_MNEG, O_CASE, O_MOV, O_CMP, O_MCOM, O_BIT, O_CLR, O_TST, O_INC, O_DEC, // +0x20 で w、+0x40 で l
    O_CVTBL = 0x98, O_CVTBW, O_MOVZBL, O_MOVZBW, O_MOVAB = 0x9E, O_PUSHAB,
    O_ADWC = 0xD8, O_SBWC = 0xD9, O_PUSHL = 0xDD, O_MOVAL = 0xDE, O_PUSHAL = 0xDF,
    O_BBS = 0xE0, O_BBC, O_BLBS = 0xE8, O_BLBC, O_EXTV = 0xEE, O_EXTZV, O_INSV,
    O_AOBLSS = 0xF2, O_AOBLEQ, O_SOBGEQ, O_SOBGTR, O_CVTLB, O_CVTLW, O_CALLS = 0xFB,
    // ここから下は命令ではないもの
    O_LABEL = 0xF000, // ラベル lab
    O_GLOB,           // 記号 o[0].sym の定義（val = 外から見える）
    O_MASK,           // 入口マスク（val）
    O_BYTE, O_WORD, O_LONG, // データ o[0]（即値か、記号 + 値）
    O_CASEW,          // ラベル lab - ラベル val の 1 ワード（CASE の表）
    O_ALIGN, O_SPACE, // val バイト
    O_DEL             // 消した命令
};

// 番地の形
enum {
    VM_NONE = 0, VM_REG, VM_IMM, // 即値 off（sym があればその番地 + off）
    VM_FIMM,             // 浮動小数点の即値（fv = メモリ上の並び）
    VM_DISP, VM_IND,     // off(rn)、*off(rn)。sym があれば絶対番地を足す
    VM_INC, VM_DEC, VM_INCI, // (rn)+、-(rn)、*(rn)+
    VM_SYM, VM_SYMI,     // 記号、*記号（PC からの距離で指す）
    VM_ABS,              // *$番地
    VM_LAB               // ラベル off（分岐の先、番地）
};
typedef struct {
    uint8_t mode, reg;
    uint8_t idx;   // 添字のレジスタ + 1（0 = なし）
    uint8_t own;   // 借りている一時レジスタの組（r0〜r5）
    uint8_t slot;  // 借りている控えの番号 + 1
    union {
        struct { int32_t off, sym; } a; // sym がなければ -1
        uint64_t fv;
    } u;
} vop_t;
typedef struct {
    uint16_t op;
    uint8_t n;     // オペランドの数
    uint8_t wide;  // 分岐の長さ: 0 = バイト、1 = ワード、2 = ロング
    int32_t lab, val;
    int32_t pos;
    vop_t o[6];
} vins_t;

typedef struct { uint8_t *data; uint32_t len, cap; } vbuf_t;
typedef struct { char *name; vbuf_t b; uint32_t bss; bool is_bss, is_text; } vsec_t;
typedef struct { char *name; int sec; uint32_t off, size; bool global, func; } vsym_t; // sec < 0: 未定義
typedef struct { int sec; uint32_t off; int type; int sym; int32_t add; } vrel_t;
typedef struct { char *name; int lab; } vlbl_t;
typedef struct { const sgcc_node_t *node; int lab; } vsw_t;

typedef struct {
    const sgcc_unit_t *unit;
    const sgcc_opts_t *opts;
    sgcc_diag_t *diag;
    int opt;
    bool near_pc; // 記号までの距離をワードで表す（vx_emit_file が先に試す形）
    FILE *list;   // -S
    int16_t opmap[512]; // 命令の番号 -> k_vx_ops の添字 + 1
    vsec_t *secs;
    int nsec, cap_sec;
    vsym_t *syms;
    int nsym, cap_sym;
    int *hash; // syms の添字 + 1
    int cap_hash;
    vrel_t *rels;
    int nrel, cap_rel;
    // 関数ごと
    vins_t *ins;
    int nins, cap_ins;
    int nlab;
    int cur_sec;
    unsigned busy;  // 使っている一時レジスタ
    unsigned used;  // 入口マスクに入れるレジスタ
    int frame;      // 局所変数と控えの大きさ
    int *slots;     // 途中の値の控え（空いていれば使い回す）。番号 i は slots[i] の位置、8 バイト
    bool *slot_used;
    int nslot, cap_slot;
    int va_off;
    const sgcc_type_t *ret_ty;
    vlbl_t *lbls;
    int nlbl, cap_lbl;
    struct { int brk, cont; } loops[128];
    int nloop;
    vsw_t *sw;
    int nsw, cap_sw;
} vctx_t;

static void vx_err(vctx_t *c, int line, const char *fmt, ...) SGCC_PRINTF_ATTR(3, 4);
static void vx_err(vctx_t *c, int line, const char *fmt, ...) {
    char msg[224];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    sgcc_error(c->diag, NULL, line, "vax: %s", msg);
}

// ---- 出力先と記号 ----
static void vx_bytes(vbuf_t *b, const void *p, uint32_t n) {
    if (b->len + n > b->cap) {
        uint32_t nc = b->cap ? b->cap * 2u : 256u;
        while (nc < b->len + n) nc *= 2u;
        b->data = (uint8_t *)realloc(b->data, nc);
        b->cap = nc;
    }
    if (n == 0) return;
    if (p) memcpy(b->data + b->len, p, n);
    else memset(b->data + b->len, 0, n);
    b->len += n;
}
static void vx_le(vbuf_t *b, uint64_t v, unsigned n) {
    uint8_t x[8];
    for (unsigned i = 0; i < n; i++) x[i] = (uint8_t)(v >> (8u * i));
    vx_bytes(b, x, n);
}
static char *vx_dup(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1u);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}
#define VX_GROW(arr, n, cap, first)                                                           \
    do {                                                                                      \
        if ((n) >= (cap)) {                                                                   \
            (cap) = (cap) ? (cap) * 2 : (first);                                              \
            (arr) = realloc((arr), (size_t)(cap) * sizeof *(arr));                            \
        }                                                                                     \
    } while (0)

static int vx_section(vctx_t *c, const char *name, bool text, bool bss) {
    for (int i = 0; i < c->nsec; i++)
        if (strcmp(c->secs[i].name, name) == 0) return i;
    VX_GROW(c->secs, c->nsec, c->cap_sec, 8);
    vsec_t *s = &c->secs[c->nsec];
    memset(s, 0, sizeof *s);
    s->name = vx_dup(name, strlen(name));
    s->is_text = text;
    s->is_bss = bss;
    return c->nsec++;
}
static uint32_t vx_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}
static int vx_find(const vctx_t *c, const char *name) {
    if (c->cap_hash == 0) return -1;
    for (uint32_t h = vx_hash(name);; h++) {
        const int k = c->hash[h & (uint32_t)(c->cap_hash - 1)];
        if (k == 0) return -1;
        if (strcmp(c->syms[k - 1].name, name) == 0) return k - 1;
    }
}
static void vx_hash_add(vctx_t *c, int i) {
    uint32_t h = vx_hash(c->syms[i].name);
    while (c->hash[h & (uint32_t)(c->cap_hash - 1)]) h++;
    c->hash[h & (uint32_t)(c->cap_hash - 1)] = i + 1;
}
static int vx_sym(vctx_t *c, const char *name) {
    const int k = vx_find(c, name);
    if (k >= 0) return k;
    VX_GROW(c->syms, c->nsym, c->cap_sym, 64);
    vsym_t *s = &c->syms[c->nsym++];
    memset(s, 0, sizeof *s);
    s->name = vx_dup(name, strlen(name));
    s->sec = -1;
    if (c->nsym * 2 > c->cap_hash) {
        c->cap_hash = c->cap_hash ? c->cap_hash * 2 : 256;
        free(c->hash);
        c->hash = (int *)calloc((size_t)c->cap_hash, sizeof *c->hash);
        for (int i = 0; i < c->nsym; i++) vx_hash_add(c, i);
    } else vx_hash_add(c, c->nsym - 1);
    return c->nsym - 1;
}
static void vx_def(vctx_t *c, int sym, int sec, uint32_t off, uint32_t size, bool global, bool func) {
    vsym_t *s = &c->syms[sym];
    if (s->sec >= 0) { vx_err(c, 0, "duplicate definition of '%s'", s->name); return; }
    s->sec = sec;
    s->off = off;
    s->size = size;
    s->global = global;
    s->func = func;
}
static void vx_reloc(vctx_t *c, int sec, uint32_t off, int type, int sym, int32_t add) {
    VX_GROW(c->rels, c->nrel, c->cap_rel, 128);
    c->rels[c->nrel++] = (vrel_t){sec, off, type, sym, add};
}
static void vx_free_labels(vctx_t *c) {
    for (int i = 0; i < c->nlbl; i++) free(c->lbls[i].name);
    c->nlbl = 0;
}
static void vx_free(vctx_t *c) {
    for (int i = 0; i < c->nsec; i++) { free(c->secs[i].name); free(c->secs[i].b.data); }
    for (int i = 0; i < c->nsym; i++) free(c->syms[i].name);
    vx_free_labels(c);
    free(c->secs); free(c->syms); free(c->hash); free(c->rels); free(c->ins);
    free(c->slots); free(c->slot_used); free(c->lbls); free(c->sw);
}

// ---- 命令を並べる ----
static vins_t *vx_add(vctx_t *c, int op) {
    VX_GROW(c->ins, c->nins, c->cap_ins, 256);
    vins_t *i = &c->ins[c->nins++];
    memset(i, 0, sizeof *i);
    i->op = (uint16_t)op;
    i->lab = -1;
    return i;
}
static vop_t vo(int mode, int reg, int32_t off, int32_t sym) {
    vop_t o;
    memset(&o, 0, sizeof o);
    o.mode = (uint8_t)mode;
    o.reg = (uint8_t)reg;
    o.u.a.off = off;
    o.u.a.sym = sym;
    return o;
}
enum { R_AP = 12, R_FP, R_SP, R_PC };
static vop_t vo_reg(int r) { return vo(VM_REG, r, 0, -1); }
static vop_t vo_imm(int32_t v) { return vo(VM_IMM, 0, v, -1); }
static vop_t vo_disp(int r, int32_t off) { return vo(VM_DISP, r, off, -1); }
static vop_t vo_push(void) { return vo(VM_DEC, R_SP, 0, -1); }
static vop_t vo_lab(int lab) { return vo(VM_LAB, 0, lab, -1); }
static void op0(vctx_t *c, int op) { (void)vx_add(c, op); }
static void op1(vctx_t *c, int op, vop_t a) {
    vins_t *i = vx_add(c, op);
    i->o[0] = a;
    i->n = 1;
}
static void op2(vctx_t *c, int op, vop_t a, vop_t b) { op1(c, op, a); vins_t *i = &c->ins[c->nins - 1]; i->o[1] = b; i->n = 2; }
static void op3(vctx_t *c, int op, vop_t a, vop_t b, vop_t d) { op2(c, op, a, b); vins_t *i = &c->ins[c->nins - 1]; i->o[2] = d; i->n = 3; }
static void op4(vctx_t *c, int op, vop_t a, vop_t b, vop_t d, vop_t e) { op3(c, op, a, b, d); vins_t *i = &c->ins[c->nins - 1]; i->o[3] = e; i->n = 4; }
static int vx_newlab(vctx_t *c) { return c->nlab++; }
static void vx_label(vctx_t *c, int lab) { vx_add(c, O_LABEL)->lab = lab; }
// 分岐の先は最後のオペランド（lab にも写す）
static void vx_br(vctx_t *c, int op, int lab) {
    op1(c, op, vo_lab(lab));
    c->ins[c->nins - 1].lab = lab;
}

#include "target_vax_asm.inc"
#include "target_vax_gen.inc"
#include "target_vax_rt.inc"

// ---- オブジェクト ----
static bool vx_write_obj(vctx_t *c, const sgcc_unit_t *unit, uint8_t **out, uint32_t *out_len) {
    sgcc_diag_t *d = c->diag;
    if (d->has_error) return false;
    sgcc_elf_module_t *m = sgcc_elf_module_new(SGCC_ELF_MACHINE_VAX, 0u, false, d);
    if (!m) return false;
    int *sec = (int *)malloc((size_t)(c->nsec + 1) * sizeof *sec);
    bool ok = true;
    for (int i = 0; i < c->nsec; i++) {
        vsec_t *s = &c->secs[i];
        sec[i] = sgcc_elf_module_add_section(m, s->name, 4, s->is_bss, d);
        const uint32_t n = s->is_bss ? s->bss : s->b.len;
        if (n) (void)sgcc_elf_module_reserve(m, sec[i], n, 4, s->is_bss ? NULL : s->b.data, d);
    }
    for (int i = 0; ok && i < c->nsym; i++) {
        const vsym_t *s = &c->syms[i];
        if (s->sec < 0) continue;
        ok = sgcc_elf_module_add_symbol(m, s->name, sec[s->sec], s->off, s->size,
                                        s->global ? SGCC_ELFB_GLOBAL : SGCC_ELFB_LOCAL,
                                        s->func ? SGCC_ELFT_FUNC : SGCC_ELFT_OBJECT, d);
    }
    for (int i = 0; ok && i < c->nrel; i++) {
        const vrel_t *r = &c->rels[i];
        const char *nm = c->syms[r->sym].name;
        const char *ref = (unit && c->syms[r->sym].sec < 0) ? sgcc_libc_ref(unit, nm) : NULL;
        ok = sgcc_elf_module_add_reloc(m, sec[r->sec], r->off, (uint32_t)r->type, ref ? ref : nm, r->add, d);
    }
    ok = ok && !d->has_error && sgcc_elf_module_write(m, out, out_len, d);
    sgcc_elf_module_free(m);
    free(sec);
    return ok;
}

static void vx_init(vctx_t *c, const sgcc_unit_t *unit, const sgcc_opts_t *opts, sgcc_diag_t *diag) {
    memset(c, 0, sizeof *c);
    c->unit = unit;
    c->opts = opts;
    c->diag = diag;
    c->opt = opts ? opts->opt_level : SGCC_OS;
    for (int i = 0; i < VX_NOPS; i++)
        c->opmap[(k_vx_ops[i].op & 0xFFu) | (k_vx_ops[i].op > 0xFFu ? 256u : 0u)] = (int16_t)(i + 1);
    c->cur_sec = vx_section(c, ".text", true, false);
}
static bool vx_check_opts(const sgcc_opts_t *opts, sgcc_diag_t *diag) {
    const char *const cpu = opts ? opts->cpu_name : NULL;
    static const char *const k_cpu[] = {"vax", "microvax", "uvax2", "microvax2", "78032", "ka630", "cvax", "vax780", "vax-11/780"};
    bool ok = !cpu || !*cpu;
    for (size_t i = 0; i < sizeof k_cpu / sizeof k_cpu[0]; i++) ok = ok || strcmp(cpu, k_cpu[i]) == 0;
    if (!ok) sgcc_error(diag, NULL, 0, "vax: unknown --cpu=%s (vax / microvax / cvax / vax780)", cpu);
    return ok;
}
static bool vx_object(const sgcc_unit_t *unit, const sgcc_opts_t *opts, bool near_pc, uint8_t **out, uint32_t *out_len,
                      sgcc_diag_t *diag) {
    vctx_t c;
    vx_init(&c, unit, opts, diag);
    c.near_pc = near_pc;
    vx_unit(&c, unit);
    const bool ok = vx_write_obj(&c, unit, out, out_len);
    vx_free(&c);
    return ok;
}
static bool vx_build_object(const sgcc_unit_t *unit, const sgcc_opts_t *opts, uint8_t **out, uint32_t *out_len,
                            sgcc_diag_t *diag) {
    return vx_check_opts(opts, diag) && vx_object(unit, opts, false, out, out_len, diag);
}
static bool vx_emit_link(const sgcc_unit_t *unit, const sgcc_opts_t *opts, bool near_pc, const char *out_path, sgcc_diag_t *diag) {
    uint8_t *b = NULL;
    uint32_t n = 0;
    if (!vx_object(unit, opts, near_pc, &b, &n, diag)) { free(b); return false; }
    sgcc_elf_obj_t *o = sgcc_elf_parse_memory(b, n, (opts && opts->app_name) ? opts->app_name : "a.o", diag);
    free(b);
    if (!o) return false;
    sgcc_elf_strip_optional(&o, 1);
    const bool ok = sgcc_elf_link_objects(&o, 1, unit->target, opts, out_path, diag);
    sgcc_elf_obj_free(o);
    return ok;
}
// 1 本の C からの出力も、オブジェクトを作ってからリンクする（経路を 1 つにする）。
// 先に距離をワードで表して作り、届かなければロングで作り直す
static bool vx_emit_file(const sgcc_unit_t *unit, const sgcc_opts_t *opts, const char *out_path, sgcc_diag_t *diag) {
    sgcc_diag_t quiet = {0};
    if (!vx_check_opts(opts, diag)) return false;
    return vx_emit_link(unit, opts, true, out_path, &quiet) || vx_emit_link(unit, opts, false, out_path, diag);
}
static bool vx_emit_asm(const sgcc_unit_t *unit, const sgcc_opts_t *opts, FILE *out, sgcc_diag_t *diag) {
    if (!vx_check_opts(opts, diag)) return false;
    vctx_t c;
    vx_init(&c, unit, opts, diag);
    c.list = out;
    fprintf(out, "# sgcc --target=%s\n", unit->target->name);
    vx_unit(&c, unit);
    const bool ok = !diag->has_error;
    vx_free(&c);
    return ok;
}

// リンクのとき（sgcc_link.c）: 起動コードと、足りない実行時の名前だけのオブジェクト
static bool vx_link_rt(const char *const *need, int n_need, uint8_t **out, uint32_t *out_len, sgcc_diag_t *diag) {
    vctx_t c;
    vx_init(&c, NULL, NULL, diag);
    vx_runtime(&c, need, n_need);
    const bool ok = vx_write_obj(&c, NULL, out, out_len);
    vx_free(&c);
    return ok;
}
sgcc_vax_rt_hook_fn sgcc_vax_get_rt_hook(void) { return vx_link_rt; }

// ---- D_floating の定数（メモリ上の並びをリトルエンディアンの整数で返す）----
// 上の 16 ビットの組から順に並ぶ。指数は 128 の下駄で 0.1f の形。入らない大きさは端に丸める
static uint64_t vx_swap(uint64_t v) { // 16 ビットの組の順を逆にする
    return (v << 48) | ((v & 0xFFFF0000u) << 16) | ((v >> 16) & 0xFFFF0000u) | (v >> 48);
}
static uint64_t vx_fp64(double d) {
    uint64_t b;
    memcpy(&b, &d, 8);
    const uint64_t sign = b & 0x8000000000000000ull, f = b & 0xFFFFFFFFFFFFFull;
    const int e = (int)((b >> 52) & 0x7FFu);
    if (e == 0x7FF && f) return vx_swap(0); // NaN は無い
    const int x = e - 1023 + 129;
    if (e == 0 || x < 1) return 0; // -0 も無い
    if (x > 255) return vx_swap(sign | 0x7FFFFFFFFFFFFFFFull);
    return vx_swap(sign | ((uint64_t)(unsigned)x << 55) | (f << 3));
}
static uint32_t vx_fp32(double d) {
    const uint64_t v = vx_swap(vx_fp64(d)); // 上の 32 ビットが F と同じ並び
    uint32_t h = (uint32_t)(v >> 32);
    if (((uint32_t)v & 0x80000000u) && (h & 0x7FFFFFFFu) != 0x7FFFFFFFu) h++; // 四捨五入（端はあふれさせない）
    return (h << 16) | (h >> 16);
}

// ---- ターゲット ----
#define VAX_MACROS                                                                            \
    "__SGCC_VAX__=1", "__vax__=1", "__vax=1", "vax=1", "__D_FLOAT=1", "__LITTLE_ENDIAN__=1",  \
    "__SIZEOF_SHORT__=2", "__SIZEOF_INT__=4", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4"
static const char *const k_vax_macros[] = {VAX_MACROS, NULL};
static const char *const k_vax_bsd_macros[] = {VAX_MACROS, "__SGCC_VAX_BSD__=1", "__unix__=1", "unix=1", "BSD=43", NULL};
#define VAX_TARGET(nm, text, ex, mac)                                                         \
    {                                                                                         \
        .name = nm, .desc = text, .ptr_size = 4, .ptr_align = 4, .long_size = 4, .long_align = 4, \
        .int_size = 4, .int_align = 4, .float_size = 4, .float_align = 4, .double_align = 4,   \
        .is_little_endian = true, .char_is_unsigned = false, .encode_fp64 = vx_fp64,           \
        .encode_fp32 = vx_fp32, .out_ext = ex, .predef_macros = mac, .emit_file = vx_emit_file, \
        .emit_asm = vx_emit_asm, .build_object = vx_build_object                               \
    }
const sgcc_target_t g_sgcc_target_vax = VAX_TARGET("vax", "DEC VAX (flat image, D_floating)", ".vax", k_vax_macros);
const sgcc_target_t g_sgcc_target_vax_bsd =
    VAX_TARGET("vax-bsd", "DEC VAX 4.3BSD a.out (ZMAGIC; --fmt=omagic for 0407)", ".out", k_vax_bsd_macros);
