// MC6809 の実行（共通の CPU の部品。口の説明は cpu6809.h）。
//
// 命令の番号は規則正しく並んでいるので、表や 256 個の case にせず、
// 上の桁で番地の作り方を、下の桁で演算を選ぶ。サイクル数も同じで、
// 「演算ごとの基本の数 + 番地の作り方の数」に分けられる（ea_of を参照）。
#include "cpu6809.h"

#include <string.h>

#define RD(a) cpu6809_rd(c, (uint16_t)(a))
#define WR(a, v) cpu6809_wr(c, (uint16_t)(a), (uint8_t)(v))

#define NZ (CPU6809_N | CPU6809_Z)
#define NZV (NZ | CPU6809_V)
#define NZVC (NZV | CPU6809_C)

/** 番地の作り方。0x80 番台から後ろの命令のビット 5-4 と同じ並び。 */
enum {
    MODE_IMM = 0, // 即値
    MODE_DIR = 1, // ダイレクトページ
    MODE_IDX = 2, // インデックス
    MODE_EXT = 3  // 16 ビットの番地
};

// ---- メモリ ----

/** PC から 1 バイト読んで進める。 */
static inline uint8_t fetch8(cpu6809_t *c) {
    const uint8_t v = RD(c->pc);
    c->pc++;
    return v;
}

/** PC から 2 バイト読んで進める（上位が先）。 */
static inline uint16_t fetch16(cpu6809_t *c) {
    const uint8_t hi = fetch8(c);
    const uint8_t lo = fetch8(c);
    return (uint16_t)((hi << 8) | lo);
}

/** 2 バイト読む（上位が先）。 */
static inline uint16_t rd16(cpu6809_t *c, uint16_t a) {
    const uint8_t hi = RD(a);
    const uint8_t lo = RD((a + 1));
    return (uint16_t)((hi << 8) | lo);
}

/** 2 バイト書く（上位が先）。 */
static inline void wr16(cpu6809_t *c, uint16_t a, uint16_t v) {
    WR(a, (v >> 8));
    WR((a + 1), v);
}

/** スタック sp（S か U）へ 1 バイト積む。 */
static inline void push8(cpu6809_t *c, uint16_t *sp, uint8_t v) {
    (*sp)--;
    WR((*sp), v);
}

/** スタック sp へ 2 バイト積む（下位が先で、メモリでは上位が前になる）。 */
static inline void push16(cpu6809_t *c, uint16_t *sp, uint16_t v) {
    push8(c, sp, (uint8_t)v);
    push8(c, sp, (uint8_t)(v >> 8));
}

/** スタック sp から 1 バイト下ろす。 */
static inline uint8_t pull8(cpu6809_t *c, uint16_t *sp) {
    const uint8_t v = RD((*sp));
    (*sp)++;
    return v;
}

/** スタック sp から 2 バイト下ろす。 */
static inline uint16_t pull16(cpu6809_t *c, uint16_t *sp) {
    const uint8_t hi = pull8(c, sp);
    const uint8_t lo = pull8(c, sp);
    return (uint16_t)((hi << 8) | lo);
}

// ---- フラグ ----

/** CC の mask のビットを bits に置き換える。 */
static inline void set_cc(cpu6809_t *c, unsigned mask, unsigned bits) {
    c->cc = (uint8_t)((c->cc & (~mask)) | bits);
}

/** 8 ビットの値の N と Z。 */
static inline unsigned nz8(unsigned v) {
    return ((((v >> 4) & CPU6809_N) | ((v & 0xFFu) ? 0u : CPU6809_Z)));
}

/** 16 ビットの値の N と Z。 */
static inline unsigned nz16(unsigned v) {
    return ((((v >> 12) & CPU6809_N) | ((v & 0xFFFFu) ? 0u : CPU6809_Z)));
}

/** 定義の無い命令。最初の 1 回だけ場所を残し、何もせずに続ける。 */
static void illegal(cpu6809_t *c, uint16_t pc) {
    if (c->illegal)
        return;
    c->illegal = true;
    c->illegal_pc = pc;
}

// ---- 番地の作り方 ----

/** インデックスの後ろのバイトが選ぶレジスタ（X・Y・U・S）。 */
static uint16_t *idx_reg(cpu6809_t *c, uint8_t post) {
    switch (((post >> 5) & 3u)) {
    case 0:
        return (&c->x);
    case 1:
        return (&c->y);
    case 2:
        return (&c->u);
    default:
        return (&c->s);
    }
}

/**
 * インデックスの番地を作る。自動の増減もここで済ませる。
 * 読む値やしまう値のレジスタは、これを呼んだあとに見ること
 * （STX ,X++ は増えたあとの X をしまう）。
 */
static uint16_t ea_indexed(cpu6809_t *c) {
    const uint16_t at = (uint16_t)(c->pc - 1u);
    const uint8_t post = fetch8(c);
    uint16_t *r = idx_reg(c, post);
    const bool indirect = (((post & 0x10u) != 0));
    uint16_t ea = (*r);

    if ((!(post & 0x80u))) { // 5 ビットの差
        c->cycles += 1;
        return (uint16_t)(ea + (((post & 0x1Fu) ^ 0x10u) - 0x10u));
    }

    switch ((post & 0x0Fu)) {
    case 0x0: // ,R+（間接は定義が無い）
        *r = (uint16_t)(ea + 1u);
        c->cycles += 2;
        if (indirect)
            illegal(c, at);
        break;
    case 0x1: // ,R++
        *r = (uint16_t)(ea + 2u);
        c->cycles += 3;
        break;
    case 0x2: // ,-R（間接は定義が無い）
        ea = (uint16_t)(ea - 1u);
        *r = ea;
        c->cycles += 2;
        if (indirect)
            illegal(c, at);
        break;
    case 0x3: // ,--R
        ea = (uint16_t)(ea - 2u);
        *r = ea;
        c->cycles += 3;
        break;
    case 0x4: // ,R
        break;
    case 0x5: // B,R
        ea = (uint16_t)(ea + (int8_t)c->b);
        c->cycles += 1;
        break;
    case 0x6: // A,R
        ea = (uint16_t)(ea + (int8_t)c->a);
        c->cycles += 1;
        break;
    case 0x8: // n8,R
        ea = (uint16_t)(ea + (int8_t)fetch8(c));
        c->cycles += 1;
        break;
    case 0x9: // n16,R
        ea = (uint16_t)(ea + fetch16(c));
        c->cycles += 4;
        break;
    case 0xB: // D,R
        ea = (uint16_t)(ea + cpu6809_d(c));
        c->cycles += 4;
        break;
    case 0xC: { // n8,PCR（差を読んだあとの PC から）
        const int8_t off = (int8_t)fetch8(c);
        ea = (uint16_t)(c->pc + off);
        c->cycles += 1;
        break;
    }
    case 0xD: { // n16,PCR
        const uint16_t off = fetch16(c);
        ea = (uint16_t)(c->pc + off);
        c->cycles += 5;
        break;
    }
    case 0xF: // [n16]（間接でない形は定義が無い）
        ea = fetch16(c);
        c->cycles += 2;
        if ((!indirect))
            illegal(c, at);
        break;
    default:
        illegal(c, at);
        break;
    }

    if (indirect) {
        ea = rd16(c, ea);
        c->cycles += 3;
    }
    return ea;
}

/** mode（即値のほか）の番地を作り、即値との差のサイクル数を足す。 */
static uint16_t ea_of(cpu6809_t *c, unsigned mode) {
    switch (mode) {
    case MODE_DIR:
        c->cycles += 2;
        return (uint16_t)((c->dp << 8) | fetch8(c));
    case MODE_IDX:
        c->cycles += 2;
        return ea_indexed(c);
    default: // MODE_EXT
        c->cycles += 3;
        return fetch16(c);
    }
}

/** 8 ビットの値を mode で読む。 */
static inline uint8_t load8(cpu6809_t *c, unsigned mode) {
    return (((mode == MODE_IMM) ? fetch8(c) : RD(ea_of(c, mode))));
}

/** 16 ビットの値を mode で読む。 */
static inline uint16_t load16(cpu6809_t *c, unsigned mode) {
    return (((mode == MODE_IMM) ? fetch16(c) : rd16(c, ea_of(c, mode))));
}

// ---- 演算 ----

/** a + m + cin。H も決まる。 */
static uint8_t add8(cpu6809_t *c, unsigned a, unsigned m, unsigned cin) {
    const unsigned r = (((a + m) + cin));
    const unsigned h = (((((a ^ m) ^ r) & 0x10u) << 1));
    const unsigned v = (((((a ^ r) & (m ^ r)) & 0x80u) >> 6));
    set_cc(c, (CPU6809_H | NZVC), (((nz8(r) | h) | v) | ((r >> 8) & 1u)));
    return (uint8_t)r;
}

/** a - m - bin。H は変えない。 */
static uint8_t sub8(cpu6809_t *c, unsigned a, unsigned m, unsigned bin) {
    const unsigned r = (((a - m) - bin));
    const unsigned v = (((((a ^ m) & (a ^ r)) & 0x80u) >> 6));
    set_cc(c, NZVC, ((nz8(r) | v) | ((r >> 8) & 1u)));
    return (uint8_t)r;
}

/** 16 ビットの a + m。 */
static uint16_t add16(cpu6809_t *c, uint32_t a, uint32_t m) {
    const uint32_t r = ((a + m));
    const uint32_t v = (((((a ^ r) & (m ^ r)) & 0x8000u) >> 14));
    set_cc(c, NZVC, ((nz16(r) | v) | ((r >> 16) & 1u)));
    return (uint16_t)r;
}

/** 16 ビットの a - m。 */
static uint16_t sub16(cpu6809_t *c, uint32_t a, uint32_t m) {
    const uint32_t r = ((a - m));
    const uint32_t v = (((((a ^ m) & (a ^ r)) & 0x8000u) >> 14));
    set_cc(c, NZVC, ((nz16(r) | v) | ((r >> 16) & 1u)));
    return (uint16_t)r;
}

/** 右へずらす仲間（LSR・ROR・ASR）。top は新しいビット 7。V は変えない。 */
static uint8_t shift_right(cpu6809_t *c, unsigned v, unsigned top) {
    const unsigned r = (((v >> 1) | top));
    set_cc(c, (NZ | CPU6809_C), (nz8(r) | (v & 1u)));
    return (uint8_t)r;
}

/** 左へずらす仲間（ASL・ROL）。low は新しいビット 0。 */
static uint8_t shift_left(cpu6809_t *c, unsigned v, unsigned low) {
    const unsigned r = (((v << 1) | low));
    const unsigned ovf = ((((v ^ r) & 0x80u) >> 6));
    set_cc(c, NZVC, ((nz8(r) | ovf) | (v >> 7)));
    return (uint8_t)r;
}

/**
 * 1 つの値の演算（NEG〜CLR）。low は命令の下の桁。
 * 戻り値は新しい値。定義の無い番号では *bad を立て、値もフラグも変えない。
 */
static uint8_t unary(cpu6809_t *c, unsigned low, uint8_t v, bool *bad) {
    const unsigned carry = ((c->cc & CPU6809_C));
    uint8_t r = v;
    switch (low) {
    case 0x0: // NEG
        r = sub8(c, 0, v, 0);
        break;
    case 0x3: // COM
        r = (uint8_t)(~v);
        set_cc(c, NZVC, (nz8(r) | CPU6809_C));
        break;
    case 0x4: // LSR
        r = shift_right(c, v, 0);
        break;
    case 0x6: // ROR
        r = shift_right(c, v, (carry << 7));
        break;
    case 0x7: // ASR
        r = shift_right(c, v, (v & 0x80u));
        break;
    case 0x8: // ASL
        r = shift_left(c, v, 0);
        break;
    case 0x9: // ROL
        r = shift_left(c, v, carry);
        break;
    case 0xA: // DEC（C は変えない）
        r = (uint8_t)(v - 1u);
        set_cc(c, NZV, (nz8(r) | ((v == 0x80u) ? CPU6809_V : 0u)));
        break;
    case 0xC: // INC（C は変えない）
        r = (uint8_t)(v + 1u);
        set_cc(c, NZV, (nz8(r) | ((v == 0x7Fu) ? CPU6809_V : 0u)));
        break;
    case 0xD: // TST
        set_cc(c, NZV, nz8(v));
        break;
    case 0xF: // CLR
        r = 0;
        set_cc(c, NZVC, CPU6809_Z);
        break;
    default:
        *bad = true;
        break;
    }
    return r;
}

/** 加算のあとの A を 10 進に直す（DAA）。C は立つことはあっても消えない。 */
static void daa(cpu6809_t *c) {
    const unsigned lo = ((c->a & 0x0Fu));
    const unsigned hi = ((c->a & 0xF0u));
    unsigned fix = 0;
    if (((c->cc & CPU6809_H) || (lo > 9u)))
        fix |= 0x06u;
    if ((((c->cc & CPU6809_C) || (hi > 0x90u)) || ((hi > 0x80u) && (lo > 9u))))
        fix |= 0x60u;
    const unsigned r = ((c->a + fix));
    c->a = (uint8_t)r;
    set_cc(c, NZ, nz8(r));
    c->cc = (uint8_t)(c->cc | ((r >> 8) & CPU6809_C));
}

/** 分岐の条件。命令の下の桁のとおりで、奇数は 1 つ前の逆。 */
static bool branch_cond(const cpu6809_t *c, unsigned op) {
    const bool cf = (((c->cc & CPU6809_C) != 0));
    const bool vf = (((c->cc & CPU6809_V) != 0));
    const bool zf = (((c->cc & CPU6809_Z) != 0));
    const bool nf = (((c->cc & CPU6809_N) != 0));
    bool t;
    switch (((op >> 1) & 7u)) {
    case 0: // BRA / BRN
        t = true;
        break;
    case 1: // BHI / BLS
        t = (!(cf || zf));
        break;
    case 2: // BCC / BCS
        t = (!cf);
        break;
    case 3: // BNE / BEQ
        t = (!zf);
        break;
    case 4: // BVC / BVS
        t = (!vf);
        break;
    case 5: // BPL / BMI
        t = (!nf);
        break;
    case 6: // BGE / BLT
        t = ((nf == vf));
        break;
    default: // BGT / BLE
        t = (((!zf) && (nf == vf)));
        break;
    }
    return (((op & 1u) ? (!t) : t));
}

// ---- レジスタの転送とスタック ----

/** TFR / EXG の番号の値。8 ビットのレジスタは上位を 1 で埋める。 */
static uint16_t tfr_get(const cpu6809_t *c, unsigned code) {
    switch (code) {
    case 0x0:
        return cpu6809_d(c);
    case 0x1:
        return c->x;
    case 0x2:
        return c->y;
    case 0x3:
        return c->u;
    case 0x4:
        return c->s;
    case 0x5:
        return c->pc;
    case 0x8:
        return (uint16_t)(0xFF00u | c->a);
    case 0x9:
        return (uint16_t)(0xFF00u | c->b);
    case 0xA:
        return (uint16_t)(0xFF00u | c->cc);
    case 0xB:
        return (uint16_t)(0xFF00u | c->dp);
    default:
        return 0xFFFFu;
    }
}

/** TFR / EXG の番号のレジスタへ入れる。8 ビットなら下位だけ。 */
static void tfr_set(cpu6809_t *c, unsigned code, uint16_t v) {
    switch (code) {
    case 0x0:
        cpu6809_set_d(c, v);
        break;
    case 0x1:
        c->x = v;
        break;
    case 0x2:
        c->y = v;
        break;
    case 0x3:
        c->u = v;
        break;
    case 0x4:
        c->s = v;
        c->s_loaded = true;
        break;
    case 0x5:
        c->pc = v;
        break;
    case 0x8:
        c->a = (uint8_t)v;
        break;
    case 0x9:
        c->b = (uint8_t)v;
        break;
    case 0xA:
        c->cc = (uint8_t)v;
        break;
    case 0xB:
        c->dp = (uint8_t)v;
        break;
    default: // 無い番号への転送は捨てる
        break;
    }
}

/** PSHS / PSHU。sp は積む先、other はもう片方のスタックの値。 */
static void push_regs(cpu6809_t *c, uint16_t *sp, uint16_t other,
                      unsigned mask) {
    const struct {
        unsigned bit;
        uint16_t v;
    } wide[] = {{0x80u, c->pc}, {0x40u, other}, {0x20u, c->y}, {0x10u, c->x}};
    const struct {
        unsigned bit;
        uint8_t v;
    } narrow[] = {{0x08u, c->dp}, {0x04u, c->b}, {0x02u, c->a}, {0x01u, c->cc}};
    for (unsigned i = 0; (i < 4u); (i++)) {
        if ((mask & wide[i].bit)) {
            push16(c, sp, wide[i].v);
            c->cycles += 2;
        }
    }
    for (unsigned i = 0; (i < 4u); (i++)) {
        if ((mask & narrow[i].bit)) {
            push8(c, sp, narrow[i].v);
            c->cycles += 1;
        }
    }
}

/** PULS / PULU。sp は下ろす元、other はもう片方のスタック。 */
static void pull_regs(cpu6809_t *c, uint16_t *sp, uint16_t *other,
                      unsigned mask) {
    uint8_t *const narrow[] = {(&c->cc), (&c->a), (&c->b), (&c->dp)};
    uint16_t *const wide[] = {(&c->x), (&c->y), other, (&c->pc)};
    for (unsigned i = 0; (i < 4u); (i++)) {
        if ((mask & (1u << i))) {
            *narrow[i] = pull8(c, sp);
            c->cycles += 1;
        }
    }
    for (unsigned i = 0; (i < 4u); (i++)) {
        if ((mask & (0x10u << i))) {
            *wide[i] = pull16(c, sp);
            c->cycles += 2;
        }
    }
}

// ---- 割り込み ----

/** すべてのレジスタを S へ積む。積む CC には E を立てる。 */
static void push_entire(cpu6809_t *c) {
    c->cc |= CPU6809_E;
    push16(c, (&c->s), c->pc);
    push16(c, (&c->s), c->u);
    push16(c, (&c->s), c->y);
    push16(c, (&c->s), c->x);
    push8(c, (&c->s), c->dp);
    push8(c, (&c->s), c->b);
    push8(c, (&c->s), c->a);
    push8(c, (&c->s), c->cc);
}

/** 割り込みに入る。CWAI で待っていたときは、もう積んであるので積まない。 */
static void enter_irq(cpu6809_t *c, uint16_t vec, bool fast, uint8_t mask) {
    if (c->cwai_wait) {
        c->cwai_wait = false;
        c->cycles += 7;
    } else if (fast) {
        c->cc = (uint8_t)(c->cc & (~CPU6809_E));
        push16(c, (&c->s), c->pc);
        push8(c, (&c->s), c->cc);
        c->cycles += 10;
    } else {
        push_entire(c);
        c->cycles += 19;
    }
    c->cc |= mask;
    c->pc = rd16(c, vec);
}

/** 来ている割り込みを 1 つ受ける。受けたら true。 */
static bool take_irq(cpu6809_t *c) {
    if ((c->nmi_pending && c->s_loaded)) {
        c->nmi_pending = false;
        c->sync_wait = false;
        enter_irq(c, CPU6809_VEC_NMI, false, (CPU6809_I | CPU6809_F));
        return true;
    }
    // SYNC は、受けない設定の割り込みでも目を覚ます（そのまま次の命令へ）
    if ((c->firq_level || c->irq_level))
        c->sync_wait = false;
    if ((c->firq_level && (!(c->cc & CPU6809_F)))) {
        enter_irq(c, CPU6809_VEC_FIRQ, true, (CPU6809_I | CPU6809_F));
        return true;
    }
    if ((c->irq_level && (!(c->cc & CPU6809_I)))) {
        enter_irq(c, CPU6809_VEC_IRQ, false, CPU6809_I);
        return true;
    }
    return false;
}

/** SWIn。横取りの関数が処理しなければ、ベクタへ飛ぶ。 */
static void software_irq(cpu6809_t *c, int n) {
    c->cycles += (((n == 1) ? 19 : 20));
    if ((c->swi && c->swi(c->ctx, n)))
        return;
    push_entire(c);
    if ((n == 1)) { // I と F を立てるのは SWI だけ
        c->cc |= ((CPU6809_I | CPU6809_F));
        c->pc = rd16(c, CPU6809_VEC_SWI);
    } else {
        c->pc = rd16(c, ((n == 2) ? CPU6809_VEC_SWI2 : CPU6809_VEC_SWI3));
    }
}

/** RTI。E が立っていれば、すべてのレジスタを戻す。 */
static void rti(cpu6809_t *c) {
    c->cc = pull8(c, (&c->s));
    c->cycles += 6;
    if ((c->cc & CPU6809_E)) {
        c->a = pull8(c, (&c->s));
        c->b = pull8(c, (&c->s));
        c->dp = pull8(c, (&c->s));
        c->x = pull16(c, (&c->s));
        c->y = pull16(c, (&c->s));
        c->u = pull16(c, (&c->s));
        c->cycles += 9;
    }
    c->pc = pull16(c, (&c->s));
}

// ---- 命令 ----

/** 0x00・0x60・0x70 番台: メモリの 1 つの値の演算と JMP。 */
static void exec_mem_unary(cpu6809_t *c, unsigned low, unsigned mode,
                           uint16_t at) {
    const uint16_t ea = ea_of(c, mode);
    if ((low == 0xEu)) { // JMP
        c->cycles += 1;
        c->pc = ea;
        return;
    }
    c->cycles += 4;
    bool bad = false;
    // CLR は本物では先に読むが、I/O の受信を捨てないように読まない
    const uint8_t v = (((low == 0xFu) ? 0u : RD(ea)));
    const uint8_t r = unary(c, low, v, (&bad));
    if (bad)
        illegal(c, at);
    else if ((low != 0xDu)) // TST は書かない
        WR(ea, r);
}

/** 0x10 番台（0x10・0x11 の前置きは除く）。 */
static void exec_misc1(cpu6809_t *c, unsigned op, uint16_t at) {
    switch (op) {
    case 0x12: // NOP
        c->cycles += 2;
        break;
    case 0x13: // SYNC
        c->sync_wait = true;
        c->cycles += 4;
        break;
    case 0x16: { // LBRA
        const uint16_t off = fetch16(c);
        c->pc = (uint16_t)(c->pc + off);
        c->cycles += 5;
        break;
    }
    case 0x17: { // LBSR
        const uint16_t off = fetch16(c);
        push16(c, (&c->s), c->pc);
        c->pc = (uint16_t)(c->pc + off);
        c->cycles += 9;
        break;
    }
    case 0x19: // DAA
        daa(c);
        c->cycles += 2;
        break;
    case 0x1A: // ORCC
        c->cc |= fetch8(c);
        c->cycles += 3;
        break;
    case 0x1C: // ANDCC
        c->cc &= fetch8(c);
        c->cycles += 3;
        break;
    case 0x1D: // SEX
        c->a = (((c->b & 0x80u) ? 0xFFu : 0u));
        set_cc(c, NZ, nz8(c->b));
        c->cycles += 2;
        break;
    case 0x1E: { // EXG
        const uint8_t post = fetch8(c);
        const uint16_t v1 = tfr_get(c, (post >> 4));
        const uint16_t v2 = tfr_get(c, (post & 0x0Fu));
        tfr_set(c, (post >> 4), v2);
        tfr_set(c, (post & 0x0Fu), v1);
        c->cycles += 8;
        break;
    }
    case 0x1F: { // TFR
        const uint8_t post = fetch8(c);
        tfr_set(c, (post & 0x0Fu), tfr_get(c, (post >> 4)));
        c->cycles += 6;
        break;
    }
    default:
        illegal(c, at);
        c->cycles += 2;
        break;
    }
}

/** 0x30 番台: LEA・スタック・戻り・SWI など。 */
static void exec_misc3(cpu6809_t *c, unsigned op, uint16_t at) {
    switch (op) {
    case 0x30: // LEAX（Z だけ変わる）
        c->x = ea_indexed(c);
        set_cc(c, CPU6809_Z, (c->x ? 0u : CPU6809_Z));
        c->cycles += 4;
        break;
    case 0x31: // LEAY
        c->y = ea_indexed(c);
        set_cc(c, CPU6809_Z, (c->y ? 0u : CPU6809_Z));
        c->cycles += 4;
        break;
    case 0x32: // LEAS（フラグは変わらない）
        c->s = ea_indexed(c);
        c->s_loaded = true;
        c->cycles += 4;
        break;
    case 0x33: // LEAU
        c->u = ea_indexed(c);
        c->cycles += 4;
        break;
    case 0x34: // PSHS
        c->cycles += 5;
        push_regs(c, (&c->s), c->u, fetch8(c));
        break;
    case 0x35: // PULS
        c->cycles += 5;
        pull_regs(c, (&c->s), (&c->u), fetch8(c));
        break;
    case 0x36: // PSHU
        c->cycles += 5;
        push_regs(c, (&c->u), c->s, fetch8(c));
        break;
    case 0x37: { // PULU
        const uint8_t mask = fetch8(c);
        c->cycles += 5;
        pull_regs(c, (&c->u), (&c->s), mask);
        if ((mask & 0x40u))
            c->s_loaded = true;
        break;
    }
    case 0x39: // RTS
        c->pc = pull16(c, (&c->s));
        c->cycles += 5;
        break;
    case 0x3A: // ABX（B は符号なし）
        c->x = (uint16_t)(c->x + c->b);
        c->cycles += 3;
        break;
    case 0x3B: // RTI
        rti(c);
        break;
    case 0x3C: // CWAI
        c->cc &= fetch8(c);
        push_entire(c);
        c->cwai_wait = true;
        c->cycles += 20;
        break;
    case 0x3D: { // MUL（C は積のビット 7。丸めに使う）
        const uint16_t r = (uint16_t)(c->a * c->b);
        cpu6809_set_d(c, r);
        set_cc(c, (CPU6809_Z | CPU6809_C),
               ((r ? 0u : CPU6809_Z) | ((r >> 7) & CPU6809_C)));
        c->cycles += 11;
        break;
    }
    case 0x3F: // SWI
        software_irq(c, 1);
        break;
    default:
        illegal(c, at);
        c->cycles += 2;
        break;
    }
}

/** 0x80 番台から後ろの 8 ビットの演算（A か B）。 */
static void exec_alu8(cpu6809_t *c, unsigned op, uint16_t at) {
    const unsigned mode = (((op >> 4) & 3u));
    uint8_t *acc = (((op & 0x40u) ? (&c->b) : (&c->a)));
    const unsigned low = ((op & 0x0Fu));

    c->cycles += 2;
    if ((low == 7u)) { // ST（即値の形は無い）
        if ((mode == MODE_IMM)) {
            illegal(c, at);
            return;
        }
        WR(ea_of(c, mode), (*acc));
        set_cc(c, NZV, nz8((*acc)));
        return;
    }

    const uint8_t m = load8(c, mode);
    switch (low) {
    case 0x0: // SUB
        *acc = sub8(c, (*acc), m, 0);
        return;
    case 0x1: // CMP
        (void)sub8(c, (*acc), m, 0);
        return;
    case 0x2: // SBC
        *acc = sub8(c, (*acc), m, (c->cc & CPU6809_C));
        return;
    case 0x9: // ADC
        *acc = add8(c, (*acc), m, (c->cc & CPU6809_C));
        return;
    case 0xB: // ADD
        *acc = add8(c, (*acc), m, 0);
        return;
    case 0x5: // BIT
        set_cc(c, NZV, nz8(((*acc) & m)));
        return;
    case 0x4: // AND
        *acc &= m;
        break;
    case 0x6: // LD
        *acc = m;
        break;
    case 0x8: // EOR
        *acc ^= m;
        break;
    default: // 0xA: OR
        *acc |= m;
        break;
    }
    set_cc(c, NZV, nz8((*acc)));
}

/** 16 ビットのレジスタを読み込む。base は即値の形のサイクル数。 */
static void ld16(cpu6809_t *c, uint16_t *r, unsigned mode, unsigned base) {
    const uint16_t v = load16(c, mode);
    *r = v;
    set_cc(c, NZV, nz16(v));
    c->cycles += base;
}

/** 16 ビットのレジスタをしまう。番地を作ったあとの値をしまう。 */
static void st16(cpu6809_t *c, const uint16_t *r, unsigned mode,
                 unsigned base) {
    const uint16_t ea = ea_of(c, mode);
    wr16(c, ea, (*r));
    set_cc(c, NZV, nz16((*r)));
    c->cycles += base;
}

/** 16 ビットのレジスタと比べる。番地を作ったあとの値と比べる。 */
static void cmp16(cpu6809_t *c, const uint16_t *r, unsigned mode,
                  unsigned base) {
    const uint16_t m = load16(c, mode);
    (void)sub16(c, (*r), m);
    c->cycles += base;
}

/** BSR と JSR。 */
static void call(cpu6809_t *c, unsigned mode) {
    uint16_t to;
    if ((mode == MODE_IMM)) { // BSR
        const int8_t off = (int8_t)fetch8(c);
        to = (uint16_t)(c->pc + off);
        c->cycles += 7;
    } else {
        to = ea_of(c, mode);
        c->cycles += 5;
    }
    push16(c, (&c->s), c->pc);
    c->pc = to;
}

/** 0x80 番台から後ろの 16 ビットの命令（下の桁が 3 と C〜F）。 */
static void exec_alu16(cpu6809_t *c, unsigned op, uint16_t at) {
    const unsigned mode = (((op >> 4) & 3u));
    const unsigned low = ((op & 0x0Fu));
    const bool upper = (((op & 0x40u) != 0)); // 0xC0 番台から後ろ
    uint16_t d = cpu6809_d(c);

    if (((mode == MODE_IMM) && ((low == 0xFu) || ((low == 0xDu) && upper)))) {
        illegal(c, at); // 即値へはしまえない
        c->cycles += 2;
        return;
    }
    switch (low) {
    case 0x3: { // SUBD / ADDD
        const uint16_t m = load16(c, mode);
        cpu6809_set_d(c, (upper ? add16(c, d, m) : sub16(c, d, m)));
        c->cycles += 4;
        break;
    }
    case 0xC: // CMPX / LDD
        if (upper) {
            ld16(c, (&d), mode, 3);
            cpu6809_set_d(c, d);
        } else {
            cmp16(c, (&c->x), mode, 4);
        }
        break;
    case 0xD: // BSR・JSR / STD
        if (upper)
            st16(c, (&d), mode, 3);
        else
            call(c, mode);
        break;
    case 0xE: // LDX / LDU
        ld16(c, (upper ? (&c->u) : (&c->x)), mode, 3);
        break;
    default: // 0xF: STX / STU
        st16(c, (upper ? (&c->u) : (&c->x)), mode, 3);
        break;
    }
}

/** 0x10 の前置きのあと: 長い分岐・SWI2・CMPD・Y と S の命令。 */
static void exec_page1(cpu6809_t *c, uint16_t at) {
    const uint8_t op = fetch8(c);
    const unsigned mode = (((op >> 4) & 3u));
    const uint16_t d = cpu6809_d(c);

    if (((op >= 0x21u) && (op <= 0x2Fu))) { // LBRN〜LBLE
        const uint16_t off = fetch16(c);
        c->cycles += 5;
        if (branch_cond(c, op)) {
            c->pc = (uint16_t)(c->pc + off);
            c->cycles += 1;
        }
        return;
    }
    if ((op == 0x3Fu)) {
        software_irq(c, 2);
        return;
    }
    switch ((op & 0xCFu)) {
    case 0x83: // CMPD
        cmp16(c, (&d), mode, 5);
        return;
    case 0x8C: // CMPY
        cmp16(c, (&c->y), mode, 5);
        return;
    case 0x8E: // LDY
        ld16(c, (&c->y), mode, 4);
        return;
    case 0xCE: // LDS
        ld16(c, (&c->s), mode, 4);
        c->s_loaded = true;
        return;
    case 0x8F: // STY
    case 0xCF: // STS
        if ((mode != MODE_IMM)) {
            st16(c, ((op & 0x40u) ? (&c->s) : (&c->y)), mode, 4);
            return;
        }
        break;
    default:
        break;
    }
    illegal(c, at);
    c->cycles += 2;
}

/** 0x11 の前置きのあと: SWI3・CMPU・CMPS。 */
static void exec_page2(cpu6809_t *c, uint16_t at) {
    const uint8_t op = fetch8(c);
    const unsigned mode = (((op >> 4) & 3u));
    if ((op == 0x3Fu)) {
        software_irq(c, 3);
    } else if (((op & 0xCFu) == 0x83u)) {
        cmp16(c, (&c->u), mode, 5);
    } else if (((op & 0xCFu) == 0x8Cu)) {
        cmp16(c, (&c->s), mode, 5);
    } else {
        illegal(c, at);
        c->cycles += 2;
    }
}

/** 1 命令を読んで実行する。 */
static void exec_one(cpu6809_t *c) {
    const uint16_t at = c->pc;
    const uint8_t op = fetch8(c);
    const unsigned low = ((op & 0x0Fu));
    bool bad = false;

    switch ((op >> 4)) {
    case 0x0:
        exec_mem_unary(c, low, MODE_DIR, at);
        break;
    case 0x1:
        if ((op == 0x10u))
            exec_page1(c, at);
        else if ((op == 0x11u))
            exec_page2(c, at);
        else
            exec_misc1(c, op, at);
        break;
    case 0x2: { // 短い分岐
        const int8_t off = (int8_t)fetch8(c);
        if (branch_cond(c, op))
            c->pc = (uint16_t)(c->pc + off);
        c->cycles += 3;
        break;
    }
    case 0x3:
        exec_misc3(c, op, at);
        break;
    case 0x4:
        c->a = unary(c, low, c->a, (&bad));
        c->cycles += 2;
        break;
    case 0x5:
        c->b = unary(c, low, c->b, (&bad));
        c->cycles += 2;
        break;
    case 0x6:
        exec_mem_unary(c, low, MODE_IDX, at);
        break;
    case 0x7:
        exec_mem_unary(c, low, MODE_EXT, at);
        break;
    default:
        if (((low == 3u) || (low >= 0xCu)))
            exec_alu16(c, op, at);
        else
            exec_alu8(c, op, at);
        break;
    }
    if (bad)
        illegal(c, at);
    c->insns++;
}

// ---- 外への口 ----

/** 状態を 0 にして、読み書きの関数を結ぶ。ページの表と swi は空にする。 */
void cpu6809_init(cpu6809_t *c, uint8_t (*rd)(void *, uint16_t),
                  void (*wr)(void *, uint16_t, uint8_t), void *ctx) {
    memset(c, 0, sizeof *c);
    c->read = rd;
    c->write = wr;
    c->ctx = ctx;
    c->cc = ((CPU6809_I | CPU6809_F));
}

/**
 * リセット。線の高さ（irq_level・firq_level）と結線は変えない。
 * 本物では決まらないレジスタも、動きが毎回同じになるように 0 にする。
 */
void cpu6809_reset(cpu6809_t *c) {
    cpu6809_set_d(c, 0);
    c->dp = 0;
    c->cc = ((CPU6809_I | CPU6809_F));
    c->x = 0;
    c->y = 0;
    c->u = 0;
    c->s = 0;
    c->cycles = 0;
    c->insns = 0;
    c->halted = false;
    c->sync_wait = false;
    c->cwai_wait = false;
    c->s_loaded = false;
    c->illegal = false;
    c->nmi_pending = false;
    c->pc = rd16(c, CPU6809_VEC_RESET);
}

/** 1 命令（か割り込みの受け付け）。止まっていれば 0、待ちの間は 1。 */
uint32_t cpu6809_step(cpu6809_t *c) {
    const uint64_t start = c->cycles;
    if (c->halted)
        return 0;
    if ((!take_irq(c))) {
        if ((c->sync_wait || c->cwai_wait))
            c->cycles += 1;
        else
            exec_one(c);
    }
    return (uint32_t)(c->cycles - start);
}

/**
 * max_cycles に届くまで実行し、使った数を返す（最後の命令のぶん超える）。
 * 止まる・stop_pc に来る・SYNC か CWAI で待ちに入ると、早く戻る。
 * stop_pc から続けるときは、先に step を 1 回呼ぶ。
 */
uint32_t cpu6809_run(cpu6809_t *c, uint32_t max_cycles) {
    const uint64_t start = c->cycles;
    while (((!c->halted) && ((c->cycles - start) < max_cycles))) {
        if ((c->stop_pc_en && (c->pc == c->stop_pc)))
            break;
        (void)cpu6809_step(c);
        if ((c->sync_wait || c->cwai_wait))
            break;
    }
    return (uint32_t)(c->cycles - start);
}

/** IRQ の線の高さを決める。 */
void cpu6809_set_irq(cpu6809_t *c, bool level) {
    c->irq_level = level;
}

/** FIRQ の線の高さを決める。 */
void cpu6809_set_firq(cpu6809_t *c, bool level) {
    c->firq_level = level;
}

/** NMI を 1 回入れる。S を設定するまでは受けずに残る。 */
void cpu6809_nmi(cpu6809_t *c) {
    c->nmi_pending = true;
}
