// fdis_vax.inc — VAX の逆アセンブラ（fdisasm.c から取り込む） (MIT License)
// 書式は 4.3BSD の as と同じ（$ が即値、* が間接）。定義のない命令と番地の形は「.byte」1 バイト。
typedef struct { uint16_t op; char nm[7]; char opr[13]; } vax_op_t;
static const vax_op_t k_vax_ops[] = {
#define V(op, nm, opr) {op, nm, opr},
#include "vax_ops.inc"
#undef V
};
static uint32_t vax_le(const uint8_t *p, unsigned n) {
    uint32_t v = 0;
    for (unsigned k = 0; k < n; k++) v |= (uint32_t)p[k] << (8u * k);
    return v;
}
// 4.3BSD の a.out か（0407・0410・0413）。印が短いので、大きさと入口も見る
static bool fdis_vax_aout(const uint8_t *p, uint32_t n) {
    if (n < 32u || p[1] != 1u || p[2] || p[3] || (p[0] != 0x07u && p[0] != 0x08u && p[0] != 0x0Bu)) return false;
    const uint32_t text = vax_le(p + 4, 4), data = vax_le(p + 8, 4), at = p[0] == 0x0Bu ? 1024u : 32u;
    return text != 0 && text <= n && data <= n && at + text + data <= n && vax_le(p + 20, 4) < text;
}
static unsigned vax_opsize(char t) { return t == 'b' ? 1u : t == 'w' ? 2u : (t == 'l' || t == 'f') ? 4u : 8u; }
// 番地の形を 1 つ読む。使ったバイト数を返す。0 = 定義なし・バイト不足。at は p の番地
static uint32_t vax_spec(const uint8_t *p, uint32_t n, uint32_t at, char acc, char ty, char *t, size_t cap) {
    static const char *const k_r[16] = {"r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "ap", "fp", "sp", "pc"};
    if (n < 1u) return 0;
    uint32_t i = 1;
    unsigned m = p[0] >> 4, r = p[0] & 15u;
    char ix[8] = "";
    if (m < 4u) { // 短い即値（書く先・番地には使えない）
        if (acc != 'r') return 0;
        if (ty == 'f' || ty == 'd' || ty == 'g' || ty == 'h') { // 実数: (8 + 下 3 ビット) * 2^上 3 ビット / 16
            const unsigned v = (8u + (p[0] & 7u)) << (p[0] >> 3);
            unsigned fr = (v & 15u) * 625u, w = 4;
            while (w > 1u && fr % 10u == 0) { fr /= 10u; w--; }
            if (fr) snprintf(t, cap, "$0%c%u.%0*u", ty, v >> 4, (int)w, fr);
            else snprintf(t, cap, "$0%c%u", ty, v >> 4);
            return 1;
        }
        snprintf(t, cap, "$%u", p[0] & 63u);
        return 1;
    }
    if (m == 4u) {
        if (r == 15u || n < 2u) return 0;
        snprintf(ix, sizeof ix, "[%s]", k_r[r]);
        m = p[1] >> 4;
        r = p[1] & 15u;
        i = 2;
        if (m < 6u || (m == 8u && r == 15u)) return 0; // 添字の土台に即値・レジスタ・添字は使えない
    }
    if (m == 5u) {
        if (r == 15u || acc == 'a') return 0;
        snprintf(t, cap, "%s", k_r[r]);
        return 1;
    }
    if (m == 6u || m == 7u) {
        if (r == 15u) return 0;
        snprintf(t, cap, "%s(%s)%s", m == 7u ? "-" : "", k_r[r], ix);
        return i;
    }
    if (m == 8u && r == 15u) { // 即値
        const unsigned sz = vax_opsize(ty);
        if (acc != 'r' || n < i + sz) return 0;
        if (sz == 8u) snprintf(t, cap, "$0x%08x%08x", (unsigned)vax_le(p + i + 4, 4), (unsigned)vax_le(p + i, 4));
        else snprintf(t, cap, "$0x%x", (unsigned)vax_le(p + i, sz));
        return i + sz;
    }
    if (m == 9u && r == 15u) { // 絶対番地
        if (n < i + 4u) return 0;
        snprintf(t, cap, "*$0x%x%s", (unsigned)vax_le(p + i, 4), ix);
        return i + 4u;
    }
    if (m < 10u) { snprintf(t, cap, "%s(%s)+%s", m == 9u ? "*" : "", k_r[r], ix); return i; }
    const unsigned sz = m < 12u ? 1u : m < 14u ? 2u : 4u;
    if (n < i + sz) return 0;
    uint32_t d = vax_le(p + i, sz);
    if (sz == 1u) d = (d ^ 0x80u) - 0x80u;
    if (sz == 2u) d = (d ^ 0x8000u) - 0x8000u;
    i += sz;
    if (r == 15u) snprintf(t, cap, "%s0x%x%s", (m & 1u) ? "*" : "", (unsigned)(at + i + d), ix);
    else if (sz == 4u) snprintf(t, cap, "%s0x%x(%s)%s", (m & 1u) ? "*" : "", (unsigned)d, k_r[r], ix);
    else snprintf(t, cap, "%s%d(%s)%s", (m & 1u) ? "*" : "", (int)(int32_t)d, k_r[r], ix);
    return i;
}
static bool decvax(const uint8_t *p, uint32_t n, uint32_t addr, fdis_insn_t *out) {
    unsigned op = p[0];
    uint32_t i = 1;
    if (op == 0xFDu) {
        if (n < 2u) goto bad;
        op = 0xFD00u | p[1];
        i = 2;
    }
    const vax_op_t *e = NULL;
    for (size_t k = 0; k < sizeof k_vax_ops / sizeof k_vax_ops[0] && !e; k++)
        if (k_vax_ops[k].op == op) e = &k_vax_ops[k];
    if (!e) goto bad;
    size_t pos = (size_t)snprintf(out->text, sizeof out->text, "%s", e->nm);
    for (const char *o = e->opr; *o; o += 2) {
        char t[40];
        if (o[0] == 'b') {
            const unsigned sz = o[1] == 'b' ? 1u : 2u;
            if (n < i + sz) goto bad;
            const uint32_t d = vax_le(p + i, sz), s = (sz == 1u) ? 0x80u : 0x8000u;
            i += sz;
            snprintf(t, sizeof t, "0x%x", (unsigned)(addr + i + (d ^ s) - s));
        } else {
            const uint32_t k = vax_spec(p + i, n - i, addr + i, o[0], o[1], t, sizeof t);
            if (k == 0) goto bad;
            i += k;
        }
        if (pos < sizeof out->text) // 長すぎるものは途中で切れる
            pos += (size_t)snprintf(out->text + pos, sizeof out->text - pos, "%s%s", o == e->opr ? " " : ",", t);
    }
    out->len = (uint8_t)i;
    return true;
bad:
    out->len = 1;
    snprintf(out->text, sizeof out->text, ".byte 0x%02x", p[0]);
    return true;
}
