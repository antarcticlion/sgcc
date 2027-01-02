// sgcc_target_defs.h — ターゲットの表（sgcc_target_defs.c）とバックエンドの間の口 (MIT License)
// 2027-01-02
#ifndef SGCC_TARGET_DEFS_H
#define SGCC_TARGET_DEFS_H

#include "sgcc.h"
#include "sgcc_link.h"

// ---- バックエンドの入口 ----
#define SGCC_EMIT_FILE(fn) \
    bool fn(const sgcc_unit_t *unit, const sgcc_opts_t *opts, const char *out_path, sgcc_diag_t *diag)
#define SGCC_EMIT_ASM(fn) bool fn(const sgcc_unit_t *unit, const sgcc_opts_t *opts, FILE *out, sgcc_diag_t *diag)
#define SGCC_BUILD_OBJECT(fn) \
    bool fn(const sgcc_unit_t *unit, const sgcc_opts_t *opts, uint8_t **out, uint32_t *out_len, sgcc_diag_t *diag)
SGCC_EMIT_FILE(h10_emit_file);
SGCC_EMIT_FILE(i386_emit_file_dos32);
SGCC_EMIT_FILE(i386_emit_file_elf);
SGCC_EMIT_FILE(i386_emit_file_pe);
SGCC_EMIT_FILE(m09_emit_file);
SGCC_EMIT_FILE(m33_emit_sgx);
SGCC_EMIT_FILE(t6502_emit_file);
SGCC_EMIT_FILE(t68_emit_file);
SGCC_EMIT_FILE(tagc_emit_file);
SGCC_EMIT_FILE(tcray1_emit_file);
SGCC_EMIT_FILE(ts370_emit_file);
SGCC_EMIT_FILE(tz80_emit_file);
SGCC_EMIT_FILE(vx_emit_file);
SGCC_EMIT_FILE(x86_emit_file);
SGCC_EMIT_FILE(x64_emit_elf);
SGCC_EMIT_FILE(x64_emit_pe);
SGCC_EMIT_ASM(h10_emit_asm);
SGCC_EMIT_ASM(m09_emit_asm);
SGCC_EMIT_ASM(tagc_emit_asm);
SGCC_EMIT_ASM(tcray1_emit_asm);
SGCC_EMIT_ASM(ts370_emit_asm);
SGCC_EMIT_ASM(vx_emit_asm);
SGCC_BUILD_OBJECT(h10_build_object);
SGCC_BUILD_OBJECT(i386_build_object_elf);
SGCC_BUILD_OBJECT(m09_build_object);
SGCC_BUILD_OBJECT(m33_build_object);
SGCC_BUILD_OBJECT(t6502_build_object);
SGCC_BUILD_OBJECT(t68_build_object);
SGCC_BUILD_OBJECT(tz80_build_object);
SGCC_BUILD_OBJECT(vx_build_object);
SGCC_BUILD_OBJECT(x86_build_object);
SGCC_BUILD_OBJECT(x64_build_object);
uint64_t vx_fp64(double d);
uint32_t vx_fp32(double d);
uint64_t double_to_cray1_fp(double val);

// リンカから呼ばれるもの（型は sgcc_link.h）
bool i386_link_rt_hook(bool has_fpu, bool flat_mode, const char *const *need_syms, int n_need, uint8_t **out,
                       uint32_t *out_len, sgcc_diag_t *diag);
bool x64_link_rt(const char *const *need, int n_need, uint8_t **out, uint32_t *out_len, sgcc_diag_t *diag);
bool m09_link_rt(bool os9, bool args, const char *const *need, int n_need, uint8_t **out, uint32_t *out_len,
                 sgcc_diag_t *diag);
bool vx_link_rt(const char *const *need, int n_need, uint8_t **out, uint32_t *out_len, sgcc_diag_t *diag);
bool h10_hook_is_builtin(const char *name);
bool h10_hook_link_support(bool cpu_basic, uint32_t rt_vec_mask,
                           const char *const *builtins, int n_builtins,
                           uint16_t *mem32k, uint8_t *is_code32k,
                           uint32_t *pc_word_inout,
                           sgcc_h10_rt_sym_t *out_syms, int max_syms,
                           int *n_out_syms, sgcc_diag_t *diag);
void h10_hook_disasm_word(uint16_t addr, uint16_t w, char *out, size_t cap);

// ---- 表のほうにあって、バックエンドも使うもの ----
extern const sgcc_target_t g_sgcc_target_x86_medium, g_sgcc_target_x86_compact, g_sgcc_target_x86_large,
    g_sgcc_target_x86_huge, g_sgcc_target_x86_ne_small, g_sgcc_target_x86_ne_medium, g_sgcc_target_x86_ne_compact;
int i386_k7_sub(const sgcc_target_t *t, const sgcc_opts_t *opts); // SGCC_K7_*。0 = 該当しない
int i386_p4_sub(const sgcc_target_t *t, const sgcc_opts_t *opts); // SGCC_P4_*
int i386_k6_sub(const sgcc_target_t *t, const sgcc_opts_t *opts);

static inline bool eq_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
        a++;
        b++;
    }
    return (*a == 0 && *b == 0);
}

#endif
