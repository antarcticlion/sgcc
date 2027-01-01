// MC6809 の共通の CPU の部品。
//
// sgnano の apps/lib/cpu（cpu6502・cpu_z80 など）と同じ並びの口にしてある。
// この部品は機械（I/O・OS）のことを知らない。ヘッダは stdint / stdbool だけ。
//
//   cpu6809_init(c, rd, wr, ctx)   読み書きの関数と ctx を結ぶ
//   cpu6809_reset(c)               リセット（PC は $FFFE から読む）
//   cpu6809_step(c)                1 命令を実行し、使ったサイクル数を返す
//   cpu6809_run(c, max_cycles)     命令を続けて実行し、使った数を返す
//   cpu6809_set_irq(c, level)      IRQ の線（レベル）
//   cpu6809_set_firq(c, level)     FIRQ の線（レベル）
//   cpu6809_nmi(c)                 NMI（端で 1 回）
//   c->swi                         SWI / SWI2 / SWI3 の横取り（無ければ NULL）
//   c->stop_pc / c->stop_pc_en     run がその番地の手前で止まる
//   c->halted                      機械の側が立てると止まる
//
// 速さのため、256 バイトのページの表を持つ。表が NULL でないページは直に
// 読み書きし、NULL のページ（I/O）だけ関数を呼ぶ。
#ifndef SGNANO_APPS_LIB_CPU_CPU6809_H
#define SGNANO_APPS_LIB_CPU_CPU6809_H

#include <stdbool.h>
#include <stdint.h>

// CC のビット
#define CPU6809_C 0x01u // 桁上がり・借り
#define CPU6809_V 0x02u // あふれ
#define CPU6809_Z 0x04u // ゼロ
#define CPU6809_N 0x08u // 負
#define CPU6809_I 0x10u // IRQ を受けない
#define CPU6809_H 0x20u // 下の桁からの桁上がり（DAA 用）
#define CPU6809_F 0x40u // FIRQ を受けない
#define CPU6809_E 0x80u // すべてのレジスタをスタックに積んだ

// ベクタの番地
#define CPU6809_VEC_SWI3 0xFFF2u
#define CPU6809_VEC_SWI2 0xFFF4u
#define CPU6809_VEC_FIRQ 0xFFF6u
#define CPU6809_VEC_IRQ 0xFFF8u
#define CPU6809_VEC_SWI 0xFFFAu
#define CPU6809_VEC_NMI 0xFFFCu
#define CPU6809_VEC_RESET 0xFFFEu

/** MC6809 の状態。 */
typedef struct cpu6809 {
    uint8_t a;   ///< アキュムレーター A（D の上位）
    uint8_t b;   ///< アキュムレーター B（D の下位）
    uint8_t dp;  ///< ダイレクトページ
    uint8_t cc;  ///< 条件コード（CPU6809_C など）
    uint16_t x;  ///< インデックス X
    uint16_t y;  ///< インデックス Y
    uint16_t u;  ///< ユーザースタック
    uint16_t s;  ///< ハードウェアスタック
    uint16_t pc; ///< 次に読む番地

    uint64_t cycles; ///< リセットからのサイクル数
    uint64_t insns;  ///< リセットからの命令の数

    bool halted;         ///< 機械の側が立てる。立つと step は何もしない
    bool sync_wait;      ///< SYNC で割り込みを待っている
    bool cwai_wait;      ///< CWAI で待っている（レジスタは積み終えた）
    bool s_loaded;       ///< S を設定した（それまで NMI を受けない）
    bool illegal;        ///< 定義の無い命令に当たった（最初の 1 回だけ記録）
    uint16_t illegal_pc; ///< illegal が立ったときの命令の番地

    bool stop_pc_en;  ///< stop_pc を使う
    uint16_t stop_pc; ///< run が止まる番地

    bool irq_level;   ///< IRQ の線の高さ
    bool firq_level;  ///< FIRQ の線の高さ
    bool nmi_pending; ///< NMI の端が来て、まだ受けていない

    void *ctx; ///< 下の関数へ渡す値
    /** ページの表が NULL の番地を読む。 */
    uint8_t (*read)(void *ctx, uint16_t addr);
    /** ページの表が NULL の番地へ書く。 */
    void (*write)(void *ctx, uint16_t addr, uint8_t v);
    /** SWIn（n = 1〜3）。PC は命令の次。true なら処理済みで割り込まない。 */
    bool (*swi)(void *ctx, int n);

    const uint8_t *rd_page[256]; ///< 読みのページの表
    uint8_t *wr_page[256];       ///< 書きのページの表
} cpu6809_t;

void cpu6809_init(cpu6809_t *c, uint8_t (*rd)(void *, uint16_t),
                  void (*wr)(void *, uint16_t, uint8_t), void *ctx);
void cpu6809_reset(cpu6809_t *c);
uint32_t cpu6809_step(cpu6809_t *c);
uint32_t cpu6809_run(cpu6809_t *c, uint32_t max_cycles);
void cpu6809_set_irq(cpu6809_t *c, bool level);
void cpu6809_set_firq(cpu6809_t *c, bool level);
void cpu6809_nmi(cpu6809_t *c);

/** 1 バイト読む（ページの表を通す）。 */
static inline uint8_t cpu6809_rd(cpu6809_t *c, uint16_t a) {
    const uint8_t *p = c->rd_page[(a >> 8)];
    return ((p ? p[(a & 0xFFu)] : c->read(c->ctx, a)));
}

/** 1 バイト書く（ページの表を通す）。 */
static inline void cpu6809_wr(cpu6809_t *c, uint16_t a, uint8_t v) {
    uint8_t *p = c->wr_page[(a >> 8)];
    if (p)
        p[(a & 0xFFu)] = v;
    else
        c->write(c->ctx, a, v);
}

/** A と B をつないだ D を返す。 */
static inline uint16_t cpu6809_d(const cpu6809_t *c) {
    return (uint16_t)((c->a << 8) | c->b);
}

/** D を A と B に分けて入れる。 */
static inline void cpu6809_set_d(cpu6809_t *c, uint16_t d) {
    c->a = (uint8_t)(d >> 8);
    c->b = (uint8_t)d;
}

#endif
