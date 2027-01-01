// sgcc_link.h — sgcc のリンカースクリプト（GNU ld 風のサブセット）とセクション配置
// 2026-12-15 (MIT License)
#ifndef SGCC_LINK_H
#define SGCC_LINK_H

#include "sgcc.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct sgcc_link_script sgcc_link_script_t;

// 入力セクションの断片（関数 1 本、データ 1 個など）。名前は .text / .mysec など。
typedef struct sgcc_link_chunk {
    const char *name;  // 入力セクション名（スクリプトの *(.text .text.*) と照合）
    const char *owner; // 表示用の名前（関数名・変数名など）
    uint32_t size;
    uint32_t align;
    bool is_bss; // 中身を持たない（0 初期化）断片のヒント
    void *user;  // ターゲットが自由に使う
    // 配置結果
    bool placed;
    bool discarded;
    bool noload;
    int out_index;
    uint32_t vma;
    uint32_t lma;
} sgcc_link_chunk_t;

typedef struct sgcc_link_output {
    char *name;
    uint32_t vma;
    uint32_t lma;
    uint32_t size;
    bool noload;
    uint8_t fill; // FILL(...) の値（既定 0）
} sgcc_link_output_t;

// スクリプトをファイル／文字列から読む。
sgcc_link_script_t *sgcc_link_parse_file(const char *path, sgcc_diag_t *diag);
sgcc_link_script_t *sgcc_link_parse_string(const char *src, const char *filename,
                                           sgcc_diag_t *diag);
void sgcc_link_free(sgcc_link_script_t *ls);

// 断片をスクリプトの MEMORY / SECTIONS に従って配置する。
bool sgcc_link_layout(sgcc_link_script_t *ls, sgcc_link_chunk_t *chunks,
                      int nchunks, sgcc_diag_t *diag);

// ENTRY(...) の名前（なければ NULL）と、スクリプトで定義した記号の値。
const char *sgcc_link_entry(const sgcc_link_script_t *ls);
bool sgcc_link_symbol(const sgcc_link_script_t *ls, const char *name,
                      uint32_t *out);
const sgcc_link_output_t *sgcc_link_outputs(const sgcc_link_script_t *ls,
                                             int *n_out);
const sgcc_link_output_t *sgcc_link_chunk_output(const sgcc_link_script_t *ls,
                                                  const sgcc_link_chunk_t *ch);

// ---- ELF オブジェクト出力・読み込み・6502 リンク・逆アセンブリ（2026-12-16）----
// システムの <elf.h> に頼らず、必要な ELF32 の形だけを自前で書く/読む。
#define SGCC_ELF_MACHINE_6502 0x6502u
#define SGCC_ELF_MACHINE_M33 40u    // EM_ARM (ELF の ARM は Thumb 混在)
#define SGCC_ELF_MACHINE_X86 3u     // EM_386（16 ビット DOS と 32 ビット i386 を e_flags で区別）
#define SGCC_ELF_I386_32BIT 0x10000u // EM_386 の e_flags: 1 なら 32 ビット i386（0 は 16 ビット x86）
#define SGCC_ELF_X86_MODEL_SHIFT 20   // 16 ビット x86 の e_flags: メモリモデル（0 = tiny の .COM。x86_model_t の順）
#define SGCC_ELF_X86_MODEL(flags) (((flags) >> SGCC_ELF_X86_MODEL_SHIFT) & 7u)
#define SGCC_ELF_X86_RT_SEC ".text.x86rt"    // 実行時。どのオブジェクトにも同じものが入り、リンカは 1 つだけ残す
#define SGCC_ELF_X86_FP_SEC ".data.x86dg.fp" // 浮動小数点の定数。必ず DGROUP に置く
#define SGCC_ELF_I386_CPU(flags) ((flags) & 0xFFu) // 同、CPU 種別（i386_elf_cpu_code の値）
#define SGCC_ELF_I386_CPU_CT386 14u // C&T Super386: 0F F0..FE が MMX ではなく SuperState V 命令
#define SGCC_ELF_I386_CPU_CYRIX 18u // Cyrix 6x86MX/MII: 0F 50..5E のメモリ形が SSE ではなく EMMI
#define SGCC_ELF_MACHINE_X86_64 62u // EM_X86_64（ELFCLASS64 で読み書きする）
#define SGCC_ELF_MACHINE_Z80 220u   // EM_Z80
#define SGCC_ELF_MACHINE_68000 4u   // EM_68K
#define SGCC_ELF_MACHINE_6809 0x6809u // MC6809（sgcc 独自の番号。16 ビットのビッグエンディアン）
#define SGCC_ELF_M09_OS9 0x1u         // 同、e_flags: OS-9/6809 のモジュール用（位置独立）
#define SGCC_ELF_MACHINE_VAX 75u      // EM_VAX
#define SGCC_ELF_MACHINE_HITAC10 0x4810u // HITAC 10 (16-bit big-endian)
enum {
    SGCC_ELF_R6502_NONE = 0,
    SGCC_ELF_R6502_ABS16 = 1,   // 2 バイト絶対番地（上位バイトを CP/M-65 再配置へ）
    SGCC_ELF_R6502_ABS_LO = 2,  // 1 バイト下位
    SGCC_ELF_R6502_ABS_HI = 3,  // 1 バイト上位（再配置へ）
    SGCC_ELF_R6502_BR8 = 4,     // 相対 8 ビット分岐
    SGCC_ELF_R6502_ZP = 5       // ZP 番地バイト（値は変えず ZP 再配置表へ）
};
// 16 ビット x86 の .EXE（sgcc 独自。20 = R_386_16、21 = R_386_PC16 に足す）
enum {
    SGCC_ELF_R_X86_SEG16 = 0x80, // 2 バイト: 記号のあるセグメント（MZ の再配置へ）
    SGCC_ELF_R_X86_FAR32 = 0x81, // 4 バイト: off16:seg16
    SGCC_ELF_R_X86_LDFAR = 0x82  // MOV AX,off16 / MOV DX,seg16 の off16 の位置（seg16 は 3 バイト後）
};
// Z80 (EM_Z80) の再配置。R_Z80_8=1 / R_Z80_16=2 に合わせ、上位バイトと
// 相対 8 ビット分岐は sgcc 独自の番号にする。
enum {
    SGCC_ELF_R_Z80_8 = 1,       // 1 バイト絶対（下位バイト）
    SGCC_ELF_R_Z80_16 = 2,      // 2 バイト絶対（リトルエンディアン）
    SGCC_ELF_R_Z80_ABS_HI = 0x80, // sgcc 独自: 16 ビット値の上位バイト
    SGCC_ELF_R_Z80_BR8 = 0x81   // sgcc 独自: 相対 8 ビット分岐（PC=位置+1）
};
// 68000 (EM_68K) の e_flags 下位 2 ビット: 出力形式（0=flat, 1=Human68k, 2=CP/M-68K, 3=OS-9）
#define SGCC_ELF_68K_FMT_MASK 0x3u
// 68000 の再配置: R_68K_32=1, R_68K_PC16=5 は標準。A6 相対 d16 は sgcc 独自。
enum { SGCC_ELF_R68K_A6D16 = 0x80 };
// OS-9/68K: PC 相対の 16 ビットで届かない先へは、初期化データの終わりに置く飛び先の表（1 本 6 バイトの
// JMP 絶対番地。番地は M$IRef で直る）を A6 相対で使う。命令の長さは変わらない。
// op（番地の語の直前の語）を A6 相対の命令に直す。直せない命令（Bcc）は 0
enum { SGCC_M68K_FAR_SIZE = 6 };
static inline uint16_t sgcc_m68k_far_op(uint16_t op) {
    if (op == 0x4EBAu) return 0x4EAEu;                                       // JSR d16(PC) -> JSR d16(A6)
    if (op == 0x4EFAu) return 0x4EEEu;                                       // JMP d16(PC) -> JMP d16(A6)
    if ((op & 0xF1FFu) == 0x41FAu) return (uint16_t)(0x206Eu | (op & 0x0E00u)); // LEA d16(PC),An -> MOVEA.L d16(A6),An
    return 0;
}
// 表の k 本目を指す変位（LEA だったものは、JMP の中の番地そのものを読む）
static inline uint16_t sgcc_m68k_far_disp(uint32_t table, int k, uint16_t far_op) {
    return (uint16_t)(table + (uint32_t)k * SGCC_M68K_FAR_SIZE + ((far_op & 0xF1FFu) == 0x206Eu ? 2u : 0u) - 0x8000u);
}
// 6809 の再配置
enum {
    SGCC_ELF_R_M09_16 = 1,   // 2 バイト絶対番地
    SGCC_ELF_R_M09_PC16 = 2, // 2 バイト相対（PC = 位置 + 2）
    SGCC_ELF_R_M09_OSREF = 3 // 添字のポストバイトと 2 バイト。データなら n,Y、コード側なら n,PCR
};
// VAX の再配置。PC 相対は 値 = S + A - 位置（PC の位置の分は A に入れておく）
enum {
    SGCC_ELF_R_VAX_32 = 1,
    SGCC_ELF_R_VAX_16 = 2,
    SGCC_ELF_R_VAX_8 = 3,
    SGCC_ELF_R_VAX_PC32 = 4,
    SGCC_ELF_R_VAX_PC16 = 5,
    SGCC_ELF_R_VAX_PC8 = 6
};
// HITAC 10 (0x4810) の e_flags: bit 0 = 1 なら --cpu=basic（0 は ext）
#define SGCC_ELF_H10_CPU_BASIC 0x1u
// HITAC 10 の再配置（偶数バイト境界の 16 ビットビッグエンディアン語）
enum {
    SGCC_ELF_R_H10_WORD16 = 1, // 語番地 ((S >> 1) + A)
    SGCC_ELF_R_H10_BYTE16 = 2, // バイト番地 (S + A)
    SGCC_ELF_R_H10_AUTO16 = 3  // STT_FUNC は語番地、それ以外はバイト番地
};
enum { SGCC_ELFB_LOCAL = 0, SGCC_ELFB_GLOBAL = 1, SGCC_ELFB_WEAK = 2 };
enum {
    SGCC_ELFT_NOTYPE = 0,
    SGCC_ELFT_OBJECT = 1,
    SGCC_ELFT_FUNC = 2,
    SGCC_ELFT_SECTION = 3
};

typedef struct sgcc_elf_module sgcc_elf_module_t;
typedef struct sgcc_elf_obj sgcc_elf_obj_t;

// オブジェクト生成用（ターゲットのバックエンドが使う）
sgcc_elf_module_t *sgcc_elf_module_new(uint16_t machine, uint32_t flags,
                                       bool big_endian, sgcc_diag_t *diag);
void sgcc_elf_module_free(sgcc_elf_module_t *m);
int sgcc_elf_module_add_section(sgcc_elf_module_t *m, const char *name,
                                uint32_t align, bool is_bss,
                                sgcc_diag_t *diag);
uint32_t sgcc_elf_module_reserve(sgcc_elf_module_t *m, int sec,
                                 uint32_t size, uint32_t align,
                                 const uint8_t *data, sgcc_diag_t *diag);
bool sgcc_elf_module_add_symbol(sgcc_elf_module_t *m, const char *name,
                                int sec, uint32_t value, uint32_t size,
                                int bind, int type, sgcc_diag_t *diag);
bool sgcc_elf_module_add_reloc(sgcc_elf_module_t *m, int sec, uint32_t off,
                               uint32_t type, const char *sym,
                               int32_t addend, sgcc_diag_t *diag);
bool sgcc_elf_module_write(sgcc_elf_module_t *m, uint8_t **out,
                           uint32_t *out_len, sgcc_diag_t *diag);

// 読み込み（リンク・逆アセンブリ）
sgcc_elf_obj_t *sgcc_elf_parse_file(const char *path, sgcc_diag_t *diag);
sgcc_elf_obj_t *sgcc_elf_parse_memory(const uint8_t *data, uint32_t len,
                                      const char *name, sgcc_diag_t *diag);
void sgcc_elf_obj_free(sgcc_elf_obj_t *o);
uint16_t sgcc_elf_obj_machine(const sgcc_elf_obj_t *o);
uint32_t sgcc_elf_obj_flags(const sgcc_elf_obj_t *o);
const char *sgcc_elf_obj_name(const sgcc_elf_obj_t *o);
bool sgcc_elf_is_elf_file(const char *path);
// 未定義シンボルから実行時に必要なソース（base/math/stdio）を判定する
void sgcc_elf_runtime_needs(sgcc_elf_obj_t *const *objs, int nobjs,
                            bool *need_base, bool *need_math, int *need_stdio);
// 未定義シンボル名を重複なく集める（リンク時の実行時の入口集合に使う）
// どれかのオブジェクトが name を定義しているか
bool sgcc_elf_defines(sgcc_elf_obj_t *const *objs, int nobjs, const char *name);
// libc の口への参照の末尾の '?' を外す（sgcc_libc_ref）
void sgcc_elf_strip_optional(sgcc_elf_obj_t *const *objs, int nobjs);
bool sgcc_elf_collect_undefined(sgcc_elf_obj_t *const *objs, int nobjs,
                                char ***out_names, int *out_n);
void sgcc_elf_free_names(char **names, int n);
// 複数 ELF オブジェクトを 6502 CP/M-65 .COM にリンクし、必要ならマップと
// 全体逆アセンブリを書く。
bool sgcc_elf_link_6502(sgcc_elf_obj_t *const *objs, int nobjs,
                        const char *out_path, const char *map_path,
                        const char *disasm_path, sgcc_diag_t *diag);
// 6502 以外の全ターゲットの ELF オブジェクトリンク（-T/-Map/--disasm-out 対応）。
bool sgcc_elf_link_objects(sgcc_elf_obj_t *const *objs, int nobjs,
                           const sgcc_target_t *tgt, const sgcc_opts_t *opts,
                           const char *out_path, sgcc_diag_t *diag);
// .o（ELF）またはリンク済みの実行ファイルを逆アセンブルする。
// i386_cpu は 32 ビット x86 の CPU 種別（SGCC_ELF_I386_CPU_*、0 = 指定なし）。.o は e_flags に
// 種別を持つが、実行ファイル（ELF/PE32/LE）は持たないので、独自命令を表示するには指定がいる。
bool sgcc_elf_disasm_file(const char *path, uint32_t i386_cpu, FILE *out, sgcc_diag_t *diag);

// HITAC 10 リンカ／逆アセンブラ補助（target_hitac10.c が提供）
typedef struct {
    const char *name;
    uint16_t word_addr;
} sgcc_h10_rt_sym_t;
typedef struct {
    bool (*is_builtin)(const char *name);
    bool (*link_support)(bool cpu_basic, uint32_t rt_vec_mask,
                         const char *const *builtins, int n_builtins,
                         uint16_t *mem32k, uint8_t *is_code32k,
                         uint32_t *pc_word_inout,
                         sgcc_h10_rt_sym_t *out_syms, int max_syms,
                         int *n_out_syms, sgcc_diag_t *diag);
    void (*disasm_word)(uint16_t addr, uint16_t w, char *out, size_t cap);
} sgcc_h10_link_hooks_t;
extern const sgcc_h10_link_hooks_t g_sgcc_h10_link_hooks;
void sgcc_h10_register_link_hooks(const sgcc_h10_link_hooks_t *hooks);

// i386 リンカ実行時オブジェクト生成フック（target_i386.c が提供）
typedef bool (*sgcc_i386_rt_hook_fn)(bool has_fpu, bool flat_mode,
                                     const char *const *need_syms, int n_need,
                                     uint8_t **out, uint32_t *out_len,
                                     sgcc_diag_t *diag);
sgcc_i386_rt_hook_fn sgcc_i386_get_rt_hook(void);
void sgcc_i386_register_rt_hook(sgcc_i386_rt_hook_fn fn);
// x86-64 の実行時（_start と need にある名前）のオブジェクトを作る口。同じく登録して使う
typedef bool (*sgcc_x86_64_rt_hook_fn)(const char *const *need, int n_need, uint8_t **out,
                                       uint32_t *out_len, sgcc_diag_t *diag);
sgcc_x86_64_rt_hook_fn sgcc_x86_64_get_rt_hook(void);
void sgcc_x86_64_register_rt_hook(sgcc_x86_64_rt_hook_fn fn);
// 6809 の同じもの。args は __sgcc_start_main（argc / argv の包み）を呼ぶか
typedef bool (*sgcc_m6809_rt_hook_fn)(bool os9, bool args, const char *const *need, int n_need, uint8_t **out,
                                      uint32_t *out_len, sgcc_diag_t *diag);
sgcc_m6809_rt_hook_fn sgcc_m6809_get_rt_hook(void);
void sgcc_m6809_register_rt_hook(sgcc_m6809_rt_hook_fn fn);
// VAX の同じもの
typedef bool (*sgcc_vax_rt_hook_fn)(const char *const *need, int n_need, uint8_t **out, uint32_t *out_len,
                                    sgcc_diag_t *diag);
sgcc_vax_rt_hook_fn sgcc_vax_get_rt_hook(void);
void sgcc_vax_register_rt_hook(sgcc_vax_rt_hook_fn fn);

#endif
