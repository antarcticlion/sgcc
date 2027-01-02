// sgcc_target_defs.c — すべてのターゲットの表と、ターゲット・CPU の名前だけで決まる判定 (MIT License)
// 2027-01-02
//   コード生成（target_*.c）を読み込まなくても答えられるものだけを置く。sgnano 版では、ここは常駐し、
//   target_*.c は sgcc.ovl の部品になる（sgcc_mod.h）
#include "sgcc.h"
#include "sgcc_target_defs.h"

// ---- ARM Cortex-M33 ----
static const char *const k_m33_predefs[] = {
    "__arm__=1",
    "__thumb__=1",
    "__thumb2__=1",
    "__ARM_ARCH=8",
    "__sgnano__=1",
    "__SIZEOF_INT__=4",
    "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=4",
    "__SIZEOF_SHORT__=2",
    "__SIZEOF_LONG_LONG__=8",
    "__ILP32__=1",
    NULL
};

const sgcc_target_t g_sgcc_target_m33 = {
    .name = "m33-sgx",
    .desc = "ARM Cortex-M33 (ARMv8-M Mainline Thumb-2) -> sgnano .sgx",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .double_align = 8,
    .is_little_endian = true,
    .char_is_unsigned = true,
    .out_ext = ".sgx",
    .predef_macros = k_m33_predefs,
    .emit_file = m33_emit_sgx,
    .emit_asm = NULL,
    .build_object = m33_build_object,
};

// ---- 8086 の仲間（16 ビット） ----
static const char *const k_x86_predefs_tiny[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__TINY__=1", "__SMALL__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2",
    NULL
};
static const char *const k_x86_predefs_small[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__SMALL__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2",
    NULL
};
static const char *const k_x86_predefs_medium[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__MEDIUM__=1", "__FAR_CODE__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2",
    NULL
};
static const char *const k_x86_predefs_compact[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__COMPACT__=1", "__FAR_DATA__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    NULL
};
static const char *const k_x86_predefs_large[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__LARGE__=1", "__FAR_CODE__=1", "__FAR_DATA__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    NULL
};
static const char *const k_x86_predefs_huge[] = {
    "__SGCC_X86__=1", "__X86__=1", "__DOS__=1", "__i86__=1",
    "__HUGE__=1", "__FAR_CODE__=1", "__FAR_DATA__=1", "__HUGE_DATA__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    NULL
};
static const char *const k_x86_predefs_ne_small[] = {
    "__SGCC_X86__=1", "__SGCC_X86_NE__=1", "__X86__=1", "__i86__=1",
    "__WINDOWS__=1", "__WINDOWS_16__=1", "_WIN16=1", "_WINDOWS=1",
    "__SMALL__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2",
    NULL
};
static const char *const k_x86_predefs_ne_medium[] = {
    "__SGCC_X86__=1", "__SGCC_X86_NE__=1", "__X86__=1", "__i86__=1",
    "__WINDOWS__=1", "__WINDOWS_16__=1", "_WIN16=1", "_WINDOWS=1",
    "__MEDIUM__=1", "__FAR_CODE__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2",
    NULL
};
static const char *const k_x86_predefs_ne_compact[] = {
    "__SGCC_X86__=1", "__SGCC_X86_NE__=1", "__X86__=1", "__i86__=1",
    "__WINDOWS__=1", "__WINDOWS_16__=1", "_WIN16=1", "_WINDOWS=1",
    "__COMPACT__=1", "__FAR_DATA__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    NULL
};
static const char *const k_x86_predefs_ne_large[] = {
    "__SGCC_X86__=1", "__SGCC_X86_NE__=1", "__X86__=1", "__i86__=1",
    "__WINDOWS__=1", "__WINDOWS_16__=1", "_WIN16=1", "_WINDOWS=1",
    "__LARGE__=1", "__FAR_CODE__=1", "__FAR_DATA__=1",
    "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    NULL
};

const sgcc_target_t g_sgcc_target_x86_exe = {
    .name = "x86-exe",
    .desc = "Intel 8086/80186/80286 (16-bit DOS MZ .EXE; --model=small|compact|medium|large|huge)",
    .ptr_size = 2,
    .ptr_align = 2,
    .long_size = 4,
    .long_align = 2,
    .int_size = 2,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = true,
    .char_is_unsigned = true,
    .out_ext = ".exe",
    .predef_macros = k_x86_predefs_small,
    .emit_file = x86_emit_file,
    .emit_asm = NULL,
    .build_object = x86_build_object,
};

const sgcc_target_t g_sgcc_target_x86_medium = {
    .name = "x86-exe",
    .desc = "Intel 8086/80186/80286 (16-bit DOS MZ .EXE, medium model)",
    .ptr_size = 2, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_medium,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = x86_build_object,
};
const sgcc_target_t g_sgcc_target_x86_compact = {
    .name = "x86-exe",
    .desc = "Intel 8086/80186/80286 (16-bit DOS MZ .EXE, compact model)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_compact,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = x86_build_object,
};
const sgcc_target_t g_sgcc_target_x86_large = {
    .name = "x86-exe",
    .desc = "Intel 8086/80186/80286 (16-bit DOS MZ .EXE, large model)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_large,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = x86_build_object,
};
const sgcc_target_t g_sgcc_target_x86_huge = {
    .name = "x86-exe",
    .desc = "Intel 8086/80186/80286 (16-bit DOS MZ .EXE, huge model)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_huge,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = x86_build_object,
};

const sgcc_target_t g_sgcc_target_x86_ne = {
    .name = "x86-ne",
    .desc = "Intel 8086/80286 (16-bit Windows 3.x NE .EXE/.DLL; --model=large|compact|medium|small)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_ne_large,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = NULL,
};
const sgcc_target_t g_sgcc_target_x86_ne_small = {
    .name = "x86-ne",
    .desc = "Intel 8086/80286 (16-bit Windows 3.x NE .EXE/.DLL, small model)",
    .ptr_size = 2, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_ne_small,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = NULL,
};
const sgcc_target_t g_sgcc_target_x86_ne_medium = {
    .name = "x86-ne",
    .desc = "Intel 8086/80286 (16-bit Windows 3.x NE .EXE/.DLL, medium model)",
    .ptr_size = 2, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_ne_medium,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = NULL,
};
const sgcc_target_t g_sgcc_target_x86_ne_compact = {
    .name = "x86-ne",
    .desc = "Intel 8086/80286 (16-bit Windows 3.x NE .EXE/.DLL, compact model)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = true, .char_is_unsigned = true,
    .out_ext = ".exe", .predef_macros = k_x86_predefs_ne_compact,
    .emit_file = x86_emit_file, .emit_asm = NULL, .build_object = NULL,
};

bool sgcc_target_is_x86_ne(const sgcc_target_t *t) {
    return t == &g_sgcc_target_x86_ne ||
           t == &g_sgcc_target_x86_ne_small ||
           t == &g_sgcc_target_x86_ne_medium ||
           t == &g_sgcc_target_x86_ne_compact;
}
bool sgcc_target_is_x86_exe(const sgcc_target_t *t) {
    return t == &g_sgcc_target_x86_exe ||
           t == &g_sgcc_target_x86_medium ||
           t == &g_sgcc_target_x86_compact ||
           t == &g_sgcc_target_x86_large ||
           t == &g_sgcc_target_x86_huge ||
           sgcc_target_is_x86_ne(t);
}
bool sgcc_target_is_x86(const sgcc_target_t *t) {
    return t == &g_sgcc_target_x86 || sgcc_target_is_x86_exe(t);
}
bool sgcc_x86_has_fpu(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_x86(t)) return false;
    if (!opts || !opts->fpu_name || !*opts->fpu_name) return false;
    return !(eq_ci(opts->fpu_name, "none") || eq_ci(opts->fpu_name, "no") ||
             eq_ci(opts->fpu_name, "off") || eq_ci(opts->fpu_name, "0"));
}

#ifndef SGCC_X86_EXE
#define SGCC_X86_EXE 1
#endif

// --model でメモリモデルを選ぶ (DOS MZ: tiny..huge / Win16 NE: small|compact|medium|large)
const sgcc_target_t *sgcc_x86_select_target(const sgcc_target_t *tgt, const sgcc_opts_t *opts,
                                            sgcc_diag_t *diag) {
    if (sgcc_target_is_x86_ne(tgt)) {
        const sgcc_target_t *res = tgt;
        const char *m = opts ? opts->model_name : NULL;
        if (m && *m) {
            if (eq_ci(m, "small"))        res = &g_sgcc_target_x86_ne_small;
            else if (eq_ci(m, "medium"))  res = &g_sgcc_target_x86_ne_medium;
            else if (eq_ci(m, "compact")) res = &g_sgcc_target_x86_ne_compact;
            else if (eq_ci(m, "large"))   res = &g_sgcc_target_x86_ne;
            else {
                sgcc_error(diag, NULL, 0,
                           "x86-ne: unsupported memory model '%s' (use small, medium, compact or large)", m);
                return NULL;
            }
        }
        return res;
    }
    const sgcc_target_t *res = sgcc_target_is_x86_exe(tgt) ? tgt : &g_sgcc_target_x86;
    const char *m = opts ? opts->model_name : NULL;
    if (m && *m) {
        if (eq_ci(m, "tiny"))         res = &g_sgcc_target_x86;
        else if (eq_ci(m, "small"))   res = &g_sgcc_target_x86_exe;
        else if (eq_ci(m, "compact")) res = &g_sgcc_target_x86_compact;
        else if (eq_ci(m, "medium"))  res = &g_sgcc_target_x86_medium;
        else if (eq_ci(m, "large"))   res = &g_sgcc_target_x86_large;
        else if (eq_ci(m, "huge"))    res = &g_sgcc_target_x86_huge;
        else {
            sgcc_error(diag, NULL, 0,
                       "x86: unknown memory model '%s' (use tiny, small, compact, medium, large or huge)", m);
            return NULL;
        }
    }
    if (sgcc_target_is_x86_exe(res) && !SGCC_X86_EXE) {
        sgcc_error(diag, NULL, 0,
                   "x86: DOS .EXE output is not implemented yet (use --target=x86 for a .COM)");
        return NULL;
    }
    return res;
}

const sgcc_target_t g_sgcc_target_x86 = {
    .name = "x86",
    .desc = "Intel 8086/186/286 & NEC V20/V30/V25/V35/V33/V53 (16-bit DOS .COM; --cpu=8086|186|286|v20|v30|v25|v35|v33|v53 --fpu=none|8087|287)",
    .ptr_size = 2,
    .ptr_align = 2,
    .long_size = 4,
    .long_align = 2,
    .int_size = 2,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = true,
    .char_is_unsigned = true,
    .out_ext = ".com",
    .predef_macros = k_x86_predefs_tiny,
    .emit_file = x86_emit_file,
    .emit_asm = NULL,
    .build_object = x86_build_object,
};

// ---- IA-32（32 ビット） ----
static int i386_k7_target(const sgcc_target_t *t) {
    if (t == &g_sgcc_target_athlon || t == &g_sgcc_target_athlon_pe || t == &g_sgcc_target_athlon_dos32)
        return SGCC_K7_ATHLON;
    if (t == &g_sgcc_target_athlon_xp || t == &g_sgcc_target_athlon_xp_pe || t == &g_sgcc_target_athlon_xp_dos32)
        return SGCC_K7_XP;
    return 0;
}
// --cpu があればそちらが優先
int i386_k7_sub(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (opts && opts->cpu_name && *opts->cpu_name) return sgcc_k7_sub_from_name(opts->cpu_name);
    return i386_k7_target(t);
}
static int i386_p4_target(const sgcc_target_t *t) {
    if (t == &g_sgcc_target_pentium4 || t == &g_sgcc_target_pentium4_pe || t == &g_sgcc_target_pentium4_dos32)
        return SGCC_P4_SSE2;
    if (t == &g_sgcc_target_prescott || t == &g_sgcc_target_prescott_pe || t == &g_sgcc_target_prescott_dos32)
        return SGCC_P4_SSE3;
    return 0;
}
int i386_p4_sub(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (opts && opts->cpu_name && *opts->cpu_name) return sgcc_p4_sub_from_name(opts->cpu_name);
    return i386_p4_target(t);
}
bool sgcc_target_is_i386(const sgcc_target_t *t) {
    return t == &g_sgcc_target_i386 ||
           t == &g_sgcc_target_i386_pe ||
           t == &g_sgcc_target_i386_dos32 ||
           t == &g_sgcc_target_i486 ||
           t == &g_sgcc_target_i486_pe ||
           t == &g_sgcc_target_i486_dos32 ||
           t == &g_sgcc_target_i586 ||
           t == &g_sgcc_target_i586_pe ||
           t == &g_sgcc_target_i586_dos32 ||
           t == &g_sgcc_target_pentium_mmx ||
           t == &g_sgcc_target_pentium_mmx_pe ||
           t == &g_sgcc_target_pentium_mmx_dos32 ||
           t == &g_sgcc_target_i686 ||
           t == &g_sgcc_target_i686_pe ||
           t == &g_sgcc_target_i686_dos32 ||
           t == &g_sgcc_target_pentium2 ||
           t == &g_sgcc_target_pentium2_pe ||
           t == &g_sgcc_target_pentium2_dos32 ||
           t == &g_sgcc_target_pentium3 ||
           t == &g_sgcc_target_pentium3_pe ||
           t == &g_sgcc_target_pentium3_dos32 ||
           t == &g_sgcc_target_k6_2 ||
           t == &g_sgcc_target_k6_2_pe ||
           t == &g_sgcc_target_k6_2_dos32 ||
           t == &g_sgcc_target_k6_2plus ||
           t == &g_sgcc_target_k6_2plus_pe ||
           t == &g_sgcc_target_k6_2plus_dos32 ||
           t == &g_sgcc_target_k6_3 ||
           t == &g_sgcc_target_k6_3_pe ||
           t == &g_sgcc_target_k6_3_dos32 ||
           t == &g_sgcc_target_ct386 ||
           t == &g_sgcc_target_ct386_pe ||
           t == &g_sgcc_target_ct386_dos32 ||
           t == &g_sgcc_target_ibm386slc ||
           t == &g_sgcc_target_ibm386slc_pe ||
           t == &g_sgcc_target_ibm386slc_dos32 ||
           t == &g_sgcc_target_ibm486slc2 ||
           t == &g_sgcc_target_ibm486slc2_pe ||
           t == &g_sgcc_target_ibm486slc2_dos32 ||
           t == &g_sgcc_target_cyrix_mii ||
           t == &g_sgcc_target_cyrix_mii_pe ||
           t == &g_sgcc_target_cyrix_mii_dos32 ||
           t == &g_sgcc_target_via_c3 ||
           t == &g_sgcc_target_via_c3_pe ||
           t == &g_sgcc_target_via_c3_dos32 ||
           t == &g_sgcc_target_via_c7 ||
           t == &g_sgcc_target_via_c7_pe ||
           t == &g_sgcc_target_via_c7_dos32 ||
           t == &g_sgcc_target_via_nano ||
           t == &g_sgcc_target_via_nano_pe ||
           t == &g_sgcc_target_via_nano_dos32 ||
           t == &g_sgcc_target_kaixian ||
           t == &g_sgcc_target_kaixian_pe ||
           t == &g_sgcc_target_kaixian_dos32 || i386_k7_target(t) != 0 ||
           i386_p4_target(t) != 0;
}
bool sgcc_target_is_i386_pe(const sgcc_target_t *t) {
    return t == &g_sgcc_target_i386_pe || t == &g_sgcc_target_i486_pe ||
           t == &g_sgcc_target_i586_pe || t == &g_sgcc_target_pentium_mmx_pe ||
           t == &g_sgcc_target_i686_pe || t == &g_sgcc_target_pentium2_pe ||
           t == &g_sgcc_target_pentium3_pe || t == &g_sgcc_target_k6_2_pe ||
           t == &g_sgcc_target_k6_2plus_pe || t == &g_sgcc_target_k6_3_pe ||
           t == &g_sgcc_target_ct386_pe || t == &g_sgcc_target_ibm386slc_pe ||
           t == &g_sgcc_target_ibm486slc2_pe || t == &g_sgcc_target_cyrix_mii_pe ||
           t == &g_sgcc_target_via_c3_pe || t == &g_sgcc_target_via_c7_pe ||
           t == &g_sgcc_target_via_nano_pe || t == &g_sgcc_target_kaixian_pe ||
           t == &g_sgcc_target_athlon_pe || t == &g_sgcc_target_athlon_xp_pe ||
           t == &g_sgcc_target_pentium4_pe || t == &g_sgcc_target_prescott_pe;
}
bool sgcc_target_is_i386_dos32(const sgcc_target_t *t) {
    return t == &g_sgcc_target_i386_dos32 || t == &g_sgcc_target_i486_dos32 ||
           t == &g_sgcc_target_i586_dos32 || t == &g_sgcc_target_pentium_mmx_dos32 ||
           t == &g_sgcc_target_i686_dos32 || t == &g_sgcc_target_pentium2_dos32 ||
           t == &g_sgcc_target_pentium3_dos32 || t == &g_sgcc_target_k6_2_dos32 ||
           t == &g_sgcc_target_k6_2plus_dos32 || t == &g_sgcc_target_k6_3_dos32 ||
           t == &g_sgcc_target_ct386_dos32 || t == &g_sgcc_target_ibm386slc_dos32 ||
           t == &g_sgcc_target_ibm486slc2_dos32 || t == &g_sgcc_target_cyrix_mii_dos32 ||
           t == &g_sgcc_target_via_c3_dos32 || t == &g_sgcc_target_via_c7_dos32 ||
           t == &g_sgcc_target_via_nano_dos32 || t == &g_sgcc_target_kaixian_dos32 ||
           t == &g_sgcc_target_athlon_dos32 || t == &g_sgcc_target_athlon_xp_dos32 ||
           t == &g_sgcc_target_pentium4_dos32 || t == &g_sgcc_target_prescott_dos32;
}
static bool i386_cpu_is_486sx(const sgcc_opts_t *opts) {
    if (!opts || !opts->cpu_name) return false;
    const char *c = opts->cpu_name;
    return strcmp(c, "486sx") == 0 || strcmp(c, "i486sx") == 0 || strcmp(c, "80486sx") == 0;
}
int sgcc_i386_cpu_level(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return 0;
    if (i386_k7_sub(t, opts) || i386_p4_sub(t, opts)) return 6;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        if (strcmp(c, "386") == 0 || strcmp(c, "i386") == 0 || strcmp(c, "80386") == 0 ||
            strcmp(c, "ct386") == 0 || strcmp(c, "super386") == 0 ||
            strcmp(c, "38600dx") == 0 || strcmp(c, "38605dx") == 0 ||
            strcmp(c, "ibm386slc") == 0 || strcmp(c, "386slc") == 0)
            return 3;
        if (strcmp(c, "486") == 0 || strcmp(c, "i486") == 0 || strcmp(c, "80486") == 0 ||
            strcmp(c, "486dx") == 0 || strcmp(c, "i486dx") == 0 || strcmp(c, "80486dx") == 0 ||
            strcmp(c, "486sx") == 0 || strcmp(c, "i486sx") == 0 || strcmp(c, "80486sx") == 0 ||
            strcmp(c, "486dx2") == 0 || strcmp(c, "486dx4") == 0 ||
            strcmp(c, "ibm486slc2") == 0 || strcmp(c, "486slc2") == 0 || strcmp(c, "486slc") == 0 ||
            strcmp(c, "bluelightning") == 0 || strcmp(c, "blue-lightning") == 0 ||
            strcmp(c, "486bl") == 0 || strcmp(c, "ibm-bl") == 0)
            return 4;
        if (strcmp(c, "586") == 0 || strcmp(c, "i586") == 0 ||
            strcmp(c, "pentium") == 0 || strcmp(c, "p5") == 0 ||
            strcmp(c, "pentium-mmx") == 0 || strcmp(c, "i586-mmx") == 0 ||
            strcmp(c, "586-mmx") == 0 || strcmp(c, "p55c") == 0 ||
            strcmp(c, "mmx") == 0 || strcmp(c, "pentiummmx") == 0 ||
            strcmp(c, "k6-2") == 0 || strcmp(c, "k62") == 0 || strcmp(c, "3dnow") == 0 ||
            strcmp(c, "k6-2+") == 0 || strcmp(c, "k62+") == 0 ||
            strcmp(c, "k6-2plus") == 0 || strcmp(c, "k62plus") == 0 || strcmp(c, "3dnow+") == 0 ||
            strcmp(c, "k6-3") == 0 || strcmp(c, "k63") == 0 || strcmp(c, "k6-iii") == 0 ||
            strcmp(c, "k6-3+") == 0 || strcmp(c, "k63+") == 0 ||
            strcmp(c, "k6-3plus") == 0 || strcmp(c, "k6-iii+") == 0)
            return 5;
        if (strcmp(c, "686") == 0 || strcmp(c, "i686") == 0 ||
            strcmp(c, "pentiumpro") == 0 || strcmp(c, "pentium-pro") == 0 ||
            strcmp(c, "ppro") == 0 || strcmp(c, "p6") == 0 ||
            strcmp(c, "pentium2") == 0 || strcmp(c, "pentium-ii") == 0 ||
            strcmp(c, "pentiumii") == 0 || strcmp(c, "p2") == 0 || strcmp(c, "pii") == 0 ||
            strcmp(c, "pentium3") == 0 || strcmp(c, "pentium-iii") == 0 ||
            strcmp(c, "pentiumiii") == 0 || strcmp(c, "p3") == 0 ||
            strcmp(c, "piii") == 0 || strcmp(c, "sse") == 0 ||
            strcmp(c, "cyrix-mii") == 0 || strcmp(c, "6x86mx") == 0 ||
            strcmp(c, "mii") == 0 || strcmp(c, "emmi") == 0 ||
            strcmp(c, "via-c3") == 0 || strcmp(c, "nehemiah") == 0 || strcmp(c, "c3") == 0 ||
            strcmp(c, "via-c7") == 0 || strcmp(c, "c7") == 0 || strcmp(c, "esther") == 0 ||
            strcmp(c, "via-nano") == 0 || strcmp(c, "nano") == 0 || strcmp(c, "isaiah") == 0 ||
            strcmp(c, "kaixian") == 0 || strcmp(c, "zhaoxin") == 0 ||
            strcmp(c, "kx5000") == 0 || strcmp(c, "kx6000") == 0 || strcmp(c, "kx7000") == 0)
            return 6;
    }
    if (t == &g_sgcc_target_i686 || t == &g_sgcc_target_i686_pe || t == &g_sgcc_target_i686_dos32 ||
        t == &g_sgcc_target_pentium2 || t == &g_sgcc_target_pentium2_pe || t == &g_sgcc_target_pentium2_dos32 ||
        t == &g_sgcc_target_pentium3 || t == &g_sgcc_target_pentium3_pe || t == &g_sgcc_target_pentium3_dos32 ||
        t == &g_sgcc_target_cyrix_mii || t == &g_sgcc_target_cyrix_mii_pe || t == &g_sgcc_target_cyrix_mii_dos32 ||
        t == &g_sgcc_target_via_c3 || t == &g_sgcc_target_via_c3_pe || t == &g_sgcc_target_via_c3_dos32 ||
        t == &g_sgcc_target_via_c7 || t == &g_sgcc_target_via_c7_pe || t == &g_sgcc_target_via_c7_dos32 ||
        t == &g_sgcc_target_via_nano || t == &g_sgcc_target_via_nano_pe || t == &g_sgcc_target_via_nano_dos32 ||
        t == &g_sgcc_target_kaixian || t == &g_sgcc_target_kaixian_pe || t == &g_sgcc_target_kaixian_dos32)
        return 6;
    if (t == &g_sgcc_target_i586 || t == &g_sgcc_target_i586_pe || t == &g_sgcc_target_i586_dos32 ||
        t == &g_sgcc_target_pentium_mmx || t == &g_sgcc_target_pentium_mmx_pe ||
        t == &g_sgcc_target_pentium_mmx_dos32 ||
        t == &g_sgcc_target_k6_2 || t == &g_sgcc_target_k6_2_pe || t == &g_sgcc_target_k6_2_dos32 ||
        t == &g_sgcc_target_k6_2plus || t == &g_sgcc_target_k6_2plus_pe || t == &g_sgcc_target_k6_2plus_dos32 ||
        t == &g_sgcc_target_k6_3 || t == &g_sgcc_target_k6_3_pe || t == &g_sgcc_target_k6_3_dos32)
        return 5;
    if (t == &g_sgcc_target_i486 || t == &g_sgcc_target_i486_pe || t == &g_sgcc_target_i486_dos32 ||
        t == &g_sgcc_target_ibm486slc2 || t == &g_sgcc_target_ibm486slc2_pe || t == &g_sgcc_target_ibm486slc2_dos32)
        return 4;
    return 3;
}
bool sgcc_i386_is_486(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    return sgcc_i386_cpu_level(t, opts) >= 4;
}
bool sgcc_i386_has_mmx(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return false;
    if (i386_k7_sub(t, opts) || i386_p4_sub(t, opts)) return true;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        if (strcmp(c, "pentium-mmx") == 0 || strcmp(c, "i586-mmx") == 0 ||
            strcmp(c, "586-mmx") == 0 || strcmp(c, "p55c") == 0 ||
            strcmp(c, "mmx") == 0 || strcmp(c, "pentiummmx") == 0 ||
            strcmp(c, "pentium2") == 0 || strcmp(c, "pentium-ii") == 0 ||
            strcmp(c, "pentiumii") == 0 || strcmp(c, "p2") == 0 || strcmp(c, "pii") == 0 ||
            strcmp(c, "pentium3") == 0 || strcmp(c, "pentium-iii") == 0 ||
            strcmp(c, "pentiumiii") == 0 || strcmp(c, "p3") == 0 ||
            strcmp(c, "piii") == 0 || strcmp(c, "sse") == 0 ||
            strcmp(c, "k6-2") == 0 || strcmp(c, "k62") == 0 || strcmp(c, "3dnow") == 0 ||
            strcmp(c, "k6-2+") == 0 || strcmp(c, "k62+") == 0 ||
            strcmp(c, "k6-2plus") == 0 || strcmp(c, "k62plus") == 0 || strcmp(c, "3dnow+") == 0 ||
            strcmp(c, "k6-3") == 0 || strcmp(c, "k63") == 0 || strcmp(c, "k6-iii") == 0 ||
            strcmp(c, "k6-3+") == 0 || strcmp(c, "k63+") == 0 ||
            strcmp(c, "k6-3plus") == 0 || strcmp(c, "k6-iii+") == 0 ||
            strcmp(c, "cyrix-mii") == 0 || strcmp(c, "6x86mx") == 0 ||
            strcmp(c, "mii") == 0 || strcmp(c, "emmi") == 0 ||
            strcmp(c, "via-c3") == 0 || strcmp(c, "nehemiah") == 0 || strcmp(c, "c3") == 0 ||
            strcmp(c, "via-c7") == 0 || strcmp(c, "c7") == 0 || strcmp(c, "esther") == 0 ||
            strcmp(c, "via-nano") == 0 || strcmp(c, "nano") == 0 || strcmp(c, "isaiah") == 0 ||
            strcmp(c, "kaixian") == 0 || strcmp(c, "zhaoxin") == 0 ||
            strcmp(c, "kx5000") == 0 || strcmp(c, "kx6000") == 0 || strcmp(c, "kx7000") == 0)
            return true;
        if (strcmp(c, "386") == 0 || strcmp(c, "i386") == 0 || strcmp(c, "80386") == 0 ||
            strcmp(c, "ct386") == 0 || strcmp(c, "super386") == 0 ||
            strcmp(c, "ibm386slc") == 0 || strcmp(c, "386slc") == 0 ||
            strcmp(c, "ibm486slc2") == 0 || strcmp(c, "486slc2") == 0 ||
            strcmp(c, "bluelightning") == 0 || strcmp(c, "486bl") == 0 ||
            strcmp(c, "486") == 0 || strcmp(c, "i486") == 0 || strcmp(c, "80486") == 0 ||
            strcmp(c, "486dx") == 0 || strcmp(c, "486sx") == 0 ||
            strcmp(c, "586") == 0 || strcmp(c, "i586") == 0 ||
            strcmp(c, "pentium") == 0 || strcmp(c, "p5") == 0 ||
            strcmp(c, "686") == 0 || strcmp(c, "i686") == 0 ||
            strcmp(c, "pentiumpro") == 0 || strcmp(c, "pentium-pro") == 0 ||
            strcmp(c, "ppro") == 0 || strcmp(c, "p6") == 0)
            return false;
    }
    return t == &g_sgcc_target_pentium_mmx || t == &g_sgcc_target_pentium_mmx_pe ||
           t == &g_sgcc_target_pentium_mmx_dos32 ||
           t == &g_sgcc_target_pentium2 || t == &g_sgcc_target_pentium2_pe ||
           t == &g_sgcc_target_pentium2_dos32 ||
           t == &g_sgcc_target_pentium3 || t == &g_sgcc_target_pentium3_pe ||
           t == &g_sgcc_target_pentium3_dos32 ||
           t == &g_sgcc_target_k6_2 || t == &g_sgcc_target_k6_2_pe ||
           t == &g_sgcc_target_k6_2_dos32 ||
           t == &g_sgcc_target_k6_2plus || t == &g_sgcc_target_k6_2plus_pe ||
           t == &g_sgcc_target_k6_2plus_dos32 ||
           t == &g_sgcc_target_k6_3 || t == &g_sgcc_target_k6_3_pe ||
           t == &g_sgcc_target_k6_3_dos32 ||
           t == &g_sgcc_target_cyrix_mii || t == &g_sgcc_target_cyrix_mii_pe ||
           t == &g_sgcc_target_cyrix_mii_dos32 ||
           t == &g_sgcc_target_via_c3 || t == &g_sgcc_target_via_c3_pe ||
           t == &g_sgcc_target_via_c3_dos32 ||
           t == &g_sgcc_target_via_c7 || t == &g_sgcc_target_via_c7_pe ||
           t == &g_sgcc_target_via_c7_dos32 ||
           t == &g_sgcc_target_via_nano || t == &g_sgcc_target_via_nano_pe ||
           t == &g_sgcc_target_via_nano_dos32 ||
           t == &g_sgcc_target_kaixian || t == &g_sgcc_target_kaixian_pe ||
           t == &g_sgcc_target_kaixian_dos32;
}
bool sgcc_i386_has_sse(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return false;
    if (i386_k7_sub(t, opts)) return i386_k7_sub(t, opts) >= SGCC_K7_XP;
    if (i386_p4_sub(t, opts)) return true;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        if (strcmp(c, "pentium3") == 0 || strcmp(c, "pentium-iii") == 0 ||
            strcmp(c, "pentiumiii") == 0 || strcmp(c, "p3") == 0 ||
            strcmp(c, "piii") == 0 || strcmp(c, "sse") == 0 ||
            strcmp(c, "via-c3") == 0 || strcmp(c, "nehemiah") == 0 || strcmp(c, "c3") == 0 ||
            strcmp(c, "via-c7") == 0 || strcmp(c, "c7") == 0 || strcmp(c, "esther") == 0 ||
            strcmp(c, "via-nano") == 0 || strcmp(c, "nano") == 0 || strcmp(c, "isaiah") == 0 ||
            strcmp(c, "kaixian") == 0 || strcmp(c, "zhaoxin") == 0 ||
            strcmp(c, "kx5000") == 0 || strcmp(c, "kx6000") == 0 || strcmp(c, "kx7000") == 0)
            return true;
        return false;
    }
    return t == &g_sgcc_target_pentium3 || t == &g_sgcc_target_pentium3_pe || t == &g_sgcc_target_pentium3_dos32 ||
           t == &g_sgcc_target_via_c3 || t == &g_sgcc_target_via_c3_pe || t == &g_sgcc_target_via_c3_dos32 ||
           t == &g_sgcc_target_via_c7 || t == &g_sgcc_target_via_c7_pe || t == &g_sgcc_target_via_c7_dos32 ||
           t == &g_sgcc_target_via_nano || t == &g_sgcc_target_via_nano_pe || t == &g_sgcc_target_via_nano_dos32 ||
           t == &g_sgcc_target_kaixian || t == &g_sgcc_target_kaixian_pe || t == &g_sgcc_target_kaixian_dos32;
}
bool sgcc_i386_has_3dnow(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return false;
    if (i386_k7_sub(t, opts)) return true;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        if (strcmp(c, "k6-2") == 0 || strcmp(c, "k62") == 0 || strcmp(c, "3dnow") == 0 ||
            strcmp(c, "k6-2+") == 0 || strcmp(c, "k62+") == 0 ||
            strcmp(c, "k6-2plus") == 0 || strcmp(c, "k62plus") == 0 || strcmp(c, "3dnow+") == 0 ||
            strcmp(c, "k6-3") == 0 || strcmp(c, "k63") == 0 || strcmp(c, "k6-iii") == 0 ||
            strcmp(c, "k6-3+") == 0 || strcmp(c, "k63+") == 0 ||
            strcmp(c, "k6-3plus") == 0 || strcmp(c, "k6-iii+") == 0)
            return true;
        return false;
    }
    return t == &g_sgcc_target_k6_2 || t == &g_sgcc_target_k6_2_pe || t == &g_sgcc_target_k6_2_dos32 ||
           t == &g_sgcc_target_k6_2plus || t == &g_sgcc_target_k6_2plus_pe || t == &g_sgcc_target_k6_2plus_dos32 ||
           t == &g_sgcc_target_k6_3 || t == &g_sgcc_target_k6_3_pe || t == &g_sgcc_target_k6_3_dos32;
}
bool sgcc_i386_has_3dnow_ext(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return false;
    if (i386_k7_sub(t, opts)) return true;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        if (strcmp(c, "k6-2+") == 0 || strcmp(c, "k62+") == 0 ||
            strcmp(c, "k6-2plus") == 0 || strcmp(c, "k62plus") == 0 || strcmp(c, "3dnow+") == 0 ||
            strcmp(c, "k6-3+") == 0 || strcmp(c, "k63+") == 0 ||
            strcmp(c, "k6-3plus") == 0 || strcmp(c, "k6-iii+") == 0)
            return true;
        return false;
    }
    return t == &g_sgcc_target_k6_2plus ||
           t == &g_sgcc_target_k6_2plus_pe ||
           t == &g_sgcc_target_k6_2plus_dos32;
}
int i386_k6_sub(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        if (strcmp(c, "k6-3+") == 0 || strcmp(c, "k63+") == 0 ||
            strcmp(c, "k6-3plus") == 0 || strcmp(c, "k6-iii+") == 0) return 5;
        if (strcmp(c, "k6-3") == 0 || strcmp(c, "k63") == 0 || strcmp(c, "k6-iii") == 0) return 4;
        if (strcmp(c, "k6-2+") == 0 || strcmp(c, "k62+") == 0 ||
            strcmp(c, "k6-2plus") == 0 || strcmp(c, "k62plus") == 0 || strcmp(c, "3dnow+") == 0) return 3;
        if (strcmp(c, "k6-2") == 0 || strcmp(c, "k62") == 0 || strcmp(c, "3dnow") == 0) return 2;
        return 0;
    }
    if (t == &g_sgcc_target_k6_3 || t == &g_sgcc_target_k6_3_pe || t == &g_sgcc_target_k6_3_dos32) return 4;
    if (t == &g_sgcc_target_k6_2plus || t == &g_sgcc_target_k6_2plus_pe || t == &g_sgcc_target_k6_2plus_dos32) return 3;
    if (t == &g_sgcc_target_k6_2 || t == &g_sgcc_target_k6_2_pe || t == &g_sgcc_target_k6_2_dos32) return 2;
    return 0;
}
bool sgcc_i386_has_ct386(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return false;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        return strcmp(c, "ct386") == 0 || strcmp(c, "super386") == 0 ||
               strcmp(c, "38600dx") == 0 || strcmp(c, "38605dx") == 0;
    }
    return t == &g_sgcc_target_ct386 || t == &g_sgcc_target_ct386_pe || t == &g_sgcc_target_ct386_dos32;
}
bool sgcc_i386_has_ibm_msr(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return false;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        return strcmp(c, "ibm386slc") == 0 || strcmp(c, "386slc") == 0 ||
               strcmp(c, "ibm486slc2") == 0 || strcmp(c, "486slc2") == 0 ||
               strcmp(c, "486slc") == 0 || strcmp(c, "bluelightning") == 0 ||
               strcmp(c, "blue-lightning") == 0 || strcmp(c, "486bl") == 0 || strcmp(c, "ibm-bl") == 0;
    }
    return t == &g_sgcc_target_ibm386slc || t == &g_sgcc_target_ibm386slc_pe || t == &g_sgcc_target_ibm386slc_dos32 ||
           t == &g_sgcc_target_ibm486slc2 || t == &g_sgcc_target_ibm486slc2_pe || t == &g_sgcc_target_ibm486slc2_dos32;
}
bool sgcc_i386_has_cyrix_emmi(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return false;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        return strcmp(c, "cyrix-mii") == 0 || strcmp(c, "6x86mx") == 0 ||
               strcmp(c, "mii") == 0 || strcmp(c, "emmi") == 0;
    }
    return t == &g_sgcc_target_cyrix_mii || t == &g_sgcc_target_cyrix_mii_pe || t == &g_sgcc_target_cyrix_mii_dos32;
}
int sgcc_i386_padlock_level(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return 0;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        if (strcmp(c, "via-c3") == 0 || strcmp(c, "nehemiah") == 0 || strcmp(c, "c3") == 0) return 1;
        if (strcmp(c, "via-c7") == 0 || strcmp(c, "c7") == 0 || strcmp(c, "esther") == 0 ||
            strcmp(c, "via-nano") == 0 || strcmp(c, "nano") == 0 || strcmp(c, "isaiah") == 0 ||
            strcmp(c, "kaixian") == 0 || strcmp(c, "zhaoxin") == 0 ||
            strcmp(c, "kx5000") == 0 || strcmp(c, "kx6000") == 0 || strcmp(c, "kx7000") == 0) return 2;
        return 0;
    }
    if (t == &g_sgcc_target_via_c3 || t == &g_sgcc_target_via_c3_pe || t == &g_sgcc_target_via_c3_dos32) return 1;
    if (t == &g_sgcc_target_via_c7 || t == &g_sgcc_target_via_c7_pe || t == &g_sgcc_target_via_c7_dos32 ||
        t == &g_sgcc_target_via_nano || t == &g_sgcc_target_via_nano_pe || t == &g_sgcc_target_via_nano_dos32 ||
        t == &g_sgcc_target_kaixian || t == &g_sgcc_target_kaixian_pe || t == &g_sgcc_target_kaixian_dos32) return 2;
    return 0;
}
bool sgcc_i386_has_zhaoxin_gmi(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return false;
    if (opts && opts->cpu_name && *opts->cpu_name) {
        const char *c = opts->cpu_name;
        return strcmp(c, "kaixian") == 0 || strcmp(c, "zhaoxin") == 0 ||
               strcmp(c, "kx5000") == 0 || strcmp(c, "kx6000") == 0 || strcmp(c, "kx7000") == 0;
    }
    return t == &g_sgcc_target_kaixian || t == &g_sgcc_target_kaixian_pe || t == &g_sgcc_target_kaixian_dos32;
}
bool sgcc_i386_has_fpu(const sgcc_target_t *t, const sgcc_opts_t *opts) {
    if (!sgcc_target_is_i386(t)) return false;
    if (opts && opts->fpu_name && *opts->fpu_name) {
        const char *f = opts->fpu_name;
        if (strcmp(f, "none") == 0 || strcmp(f, "off") == 0 ||
            strcmp(f, "no") == 0 || strcmp(f, "0") == 0 || strcmp(f, "soft") == 0) {
            return false;
        }
        return true;
    }
    if (i386_cpu_is_486sx(opts)) return false; // 486SX has no on-chip FPU unless --fpu=487/486
    return true; // 387 / 486 / Pentium FPU enabled by default
}

static const char *const k_i386_macros[] = {
    "__SGCC_I386__",
    "__i386__",
    "__i386",
    "i386",
    "__linux__",
    "__unix__",
    "__ELF__",
    "__ILP32__",
    "__SIZEOF_INT__=4",
    "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=4",
    "__LITTLE_ENDIAN__=1",
    NULL
};

static const char *const k_i386_pe_macros[] = {
    "__SGCC_I386__",
    "__SGCC_I386_PE__",
    "__i386__",
    "__i386",
    "_WIN32",
    "__WIN32__",
    "WIN32",
    "__PE__",
    "__ILP32__",
    "__SIZEOF_INT__=4",
    "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=4",
    "__LITTLE_ENDIAN__=1",
    NULL
};

static const char *const k_i386_dos32_macros[] = {
    "__SGCC_I386__",
    "__SGCC_I386_DOS32__",
    "__i386__",
    "__i386",
    "__DOS__",
    "__DOS32__",
    "__DOS4G__",
    "__ILP32__",
    "__SIZEOF_INT__=4",
    "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=4",
    "__LITTLE_ENDIAN__=1",
    NULL
};

const sgcc_target_t g_sgcc_target_i386 = {
    .name = "i386",
    .desc = "Intel 80386 32-bit IA-32 + 80387 (Linux ELF32 / flat binary)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".out",
    .predef_macros = k_i386_macros,
    .emit_file = i386_emit_file_elf,
    .emit_asm = NULL,
    .build_object = i386_build_object_elf
};

const sgcc_target_t g_sgcc_target_i386_pe = {
    .name = "i386-pe",
    .desc = "Intel 80386 32-bit Windows PE32 (.EXE / .DLL)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_pe_macros,
    .emit_file = i386_emit_file_pe,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_i386_dos32 = {
    .name = "i386-dos32",
    .desc = "Intel 80386 32-bit DOS/4GW Linear Executable (LE .EXE)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_dos32_macros,
    .emit_file = i386_emit_file_dos32,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_i486 = {
    .name = "i486",
    .desc = "Intel 80486 + 486 FPU 32-bit IA-32 (Linux ELF32 / flat binary)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".out",
    .predef_macros = k_i386_macros,
    .emit_file = i386_emit_file_elf,
    .emit_asm = NULL,
    .build_object = i386_build_object_elf
};

const sgcc_target_t g_sgcc_target_i486_pe = {
    .name = "i486-pe",
    .desc = "Intel 80486 + 486 FPU 32-bit Windows PE32 (.EXE / .DLL)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_pe_macros,
    .emit_file = i386_emit_file_pe,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_i486_dos32 = {
    .name = "i486-dos32",
    .desc = "Intel 80486 + 486 FPU 32-bit DOS/4GW Linear Executable (LE .EXE)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_dos32_macros,
    .emit_file = i386_emit_file_dos32,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_i586 = {
    .name = "i586",
    .desc = "Intel Pentium (P5) + FPU 32-bit IA-32 (Linux ELF32 / flat binary)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".out",
    .predef_macros = k_i386_macros,
    .emit_file = i386_emit_file_elf,
    .emit_asm = NULL,
    .build_object = i386_build_object_elf
};

const sgcc_target_t g_sgcc_target_i586_pe = {
    .name = "i586-pe",
    .desc = "Intel Pentium (P5) + FPU 32-bit Windows PE32 (.EXE / .DLL)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_pe_macros,
    .emit_file = i386_emit_file_pe,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_i586_dos32 = {
    .name = "i586-dos32",
    .desc = "Intel Pentium (P5) + FPU 32-bit DOS/4GW Linear Executable (LE .EXE)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_dos32_macros,
    .emit_file = i386_emit_file_dos32,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_pentium_mmx = {
    .name = "pentium-mmx",
    .desc = "Intel Pentium MMX (P55C) + FPU + MMX SIMD (Linux ELF32 / flat binary)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".out",
    .predef_macros = k_i386_macros,
    .emit_file = i386_emit_file_elf,
    .emit_asm = NULL,
    .build_object = i386_build_object_elf
};

const sgcc_target_t g_sgcc_target_pentium_mmx_pe = {
    .name = "pentium-mmx-pe",
    .desc = "Intel Pentium MMX (P55C) + FPU + MMX SIMD Windows PE32 (.EXE / .DLL)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_pe_macros,
    .emit_file = i386_emit_file_pe,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_pentium_mmx_dos32 = {
    .name = "pentium-mmx-dos32",
    .desc = "Intel Pentium MMX (P55C) + FPU + MMX SIMD DOS/4GW LE (.EXE)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_dos32_macros,
    .emit_file = i386_emit_file_dos32,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_i686 = {
    .name = "i686",
    .desc = "Intel Pentium Pro (P6) + FPU + CMOV/FUCOMIP (Linux ELF32 / flat binary)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".out",
    .predef_macros = k_i386_macros,
    .emit_file = i386_emit_file_elf,
    .emit_asm = NULL,
    .build_object = i386_build_object_elf
};

const sgcc_target_t g_sgcc_target_i686_pe = {
    .name = "i686-pe",
    .desc = "Intel Pentium Pro (P6) + FPU Windows PE32 (.EXE / .DLL)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_pe_macros,
    .emit_file = i386_emit_file_pe,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_i686_dos32 = {
    .name = "i686-dos32",
    .desc = "Intel Pentium Pro (P6) + FPU DOS/4GW LE (.EXE)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_dos32_macros,
    .emit_file = i386_emit_file_dos32,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_pentium2 = {
    .name = "pentium2",
    .desc = "Intel Pentium II (P6) + FPU + MMX SIMD (Linux ELF32 / flat binary)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".out",
    .predef_macros = k_i386_macros,
    .emit_file = i386_emit_file_elf,
    .emit_asm = NULL,
    .build_object = i386_build_object_elf
};

const sgcc_target_t g_sgcc_target_pentium2_pe = {
    .name = "pentium2-pe",
    .desc = "Intel Pentium II (P6) + FPU + MMX Windows PE32 (.EXE / .DLL)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_pe_macros,
    .emit_file = i386_emit_file_pe,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_pentium2_dos32 = {
    .name = "pentium2-dos32",
    .desc = "Intel Pentium II (P6) + FPU + MMX DOS/4GW LE (.EXE)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_dos32_macros,
    .emit_file = i386_emit_file_dos32,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_pentium3 = {
    .name = "pentium3",
    .desc = "Intel Pentium III (P6) + FPU + MMX + SSE SIMD (Linux ELF32 / flat binary)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".out",
    .predef_macros = k_i386_macros,
    .emit_file = i386_emit_file_elf,
    .emit_asm = NULL,
    .build_object = i386_build_object_elf
};

const sgcc_target_t g_sgcc_target_pentium3_pe = {
    .name = "pentium3-pe",
    .desc = "Intel Pentium III (P6) + FPU + MMX + SSE Windows PE32 (.EXE / .DLL)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_pe_macros,
    .emit_file = i386_emit_file_pe,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_pentium3_dos32 = {
    .name = "pentium3-dos32",
    .desc = "Intel Pentium III (P6) + FPU + MMX + SSE DOS/4GW LE (.EXE)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_dos32_macros,
    .emit_file = i386_emit_file_dos32,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_k6_2 = {
    .name = "k6-2",
    .desc = "AMD K6-2 (P5 + FPU + MMX + 3DNow!) (Linux ELF32 / flat binary)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".out",
    .predef_macros = k_i386_macros,
    .emit_file = i386_emit_file_elf,
    .emit_asm = NULL,
    .build_object = i386_build_object_elf
};

const sgcc_target_t g_sgcc_target_k6_2_pe = {
    .name = "k6-2-pe",
    .desc = "AMD K6-2 (P5 + FPU + MMX + 3DNow!) Windows PE32 (.EXE / .DLL)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_pe_macros,
    .emit_file = i386_emit_file_pe,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_k6_2_dos32 = {
    .name = "k6-2-dos32",
    .desc = "AMD K6-2 (P5 + FPU + MMX + 3DNow!) DOS/4GW LE (.EXE)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_dos32_macros,
    .emit_file = i386_emit_file_dos32,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_k6_2plus = {
    .name = "k6-2+",
    .desc = "AMD K6-2+ (P5 + FPU + MMX + 3DNow!+) (Linux ELF32 / flat binary)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".out",
    .predef_macros = k_i386_macros,
    .emit_file = i386_emit_file_elf,
    .emit_asm = NULL,
    .build_object = i386_build_object_elf
};

const sgcc_target_t g_sgcc_target_k6_2plus_pe = {
    .name = "k6-2+-pe",
    .desc = "AMD K6-2+ (P5 + FPU + MMX + 3DNow!+) Windows PE32 (.EXE / .DLL)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_pe_macros,
    .emit_file = i386_emit_file_pe,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_k6_2plus_dos32 = {
    .name = "k6-2+-dos32",
    .desc = "AMD K6-2+ (P5 + FPU + MMX + 3DNow!+) DOS/4GW LE (.EXE)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_dos32_macros,
    .emit_file = i386_emit_file_dos32,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_k6_3 = {
    .name = "k6-3",
    .desc = "AMD K6-III (P5 + FPU + MMX + 3DNow!; --cpu=k6-3+ for 3DNow!+) (Linux ELF32 / flat)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".out",
    .predef_macros = k_i386_macros,
    .emit_file = i386_emit_file_elf,
    .emit_asm = NULL,
    .build_object = i386_build_object_elf
};

const sgcc_target_t g_sgcc_target_k6_3_pe = {
    .name = "k6-3-pe",
    .desc = "AMD K6-III (P5 + FPU + MMX + 3DNow!) Windows PE32 (.EXE / .DLL)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .float_size = 4,
    .float_align = 4,
    .double_align = 4,
    .is_little_endian = true,
    .char_is_unsigned = false,
    .encode_fp64 = NULL,
    .out_ext = ".exe",
    .predef_macros = k_i386_pe_macros,
    .emit_file = i386_emit_file_pe,
    .emit_asm = NULL,
    .build_object = NULL
};

const sgcc_target_t g_sgcc_target_k6_3_dos32 = {
    .name = "k6-3-dos32",
    .desc = "AMD K6-III (P5 + FPU + MMX + 3DNow!) DOS/4GW LE (.EXE)",
    .ptr_size = 4, .ptr_align = 4, .long_size = 4, .long_align = 4,
    .int_size = 4, .int_align = 4, .float_size = 4, .float_align = 4,
    .double_align = 4, .is_little_endian = true, .char_is_unsigned = false,
    .encode_fp64 = NULL, .out_ext = ".exe", .predef_macros = k_i386_dos32_macros,
    .emit_file = i386_emit_file_dos32, .emit_asm = NULL, .build_object = NULL
};

#define DEFINE_IA32_TRIPLE(sym, nm, desc_elf, desc_pe, desc_dos) \
const sgcc_target_t g_sgcc_target_##sym = { \
    .name = nm, .desc = desc_elf, \
    .ptr_size = 4, .ptr_align = 4, .long_size = 4, .long_align = 4, \
    .int_size = 4, .int_align = 4, .float_size = 4, .float_align = 4, \
    .double_align = 4, .is_little_endian = true, .char_is_unsigned = false, \
    .encode_fp64 = NULL, .out_ext = ".out", .predef_macros = k_i386_macros, \
    .emit_file = i386_emit_file_elf, .emit_asm = NULL, .build_object = i386_build_object_elf \
}; \
const sgcc_target_t g_sgcc_target_##sym##_pe = { \
    .name = nm "-pe", .desc = desc_pe, \
    .ptr_size = 4, .ptr_align = 4, .long_size = 4, .long_align = 4, \
    .int_size = 4, .int_align = 4, .float_size = 4, .float_align = 4, \
    .double_align = 4, .is_little_endian = true, .char_is_unsigned = false, \
    .encode_fp64 = NULL, .out_ext = ".exe", .predef_macros = k_i386_pe_macros, \
    .emit_file = i386_emit_file_pe, .emit_asm = NULL, .build_object = NULL \
}; \
const sgcc_target_t g_sgcc_target_##sym##_dos32 = { \
    .name = nm "-dos32", .desc = desc_dos, \
    .ptr_size = 4, .ptr_align = 4, .long_size = 4, .long_align = 4, \
    .int_size = 4, .int_align = 4, .float_size = 4, .float_align = 4, \
    .double_align = 4, .is_little_endian = true, .char_is_unsigned = false, \
    .encode_fp64 = NULL, .out_ext = ".exe", .predef_macros = k_i386_dos32_macros, \
    .emit_file = i386_emit_file_dos32, .emit_asm = NULL, .build_object = NULL \
};

DEFINE_IA32_TRIPLE(ct386, "ct386",
    "Chips & Technologies Super386 (386 + SuperState V SCALL/SRET/SRESUME/SVECTOR) (ELF32 / flat)",
    "Chips & Technologies Super386 Windows PE32 (.EXE / .DLL)",
    "Chips & Technologies Super386 DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(ibm386slc, "ibm386slc",
    "IBM 386SLC (386 + 387 + IBM RDMSR/WRMSR L1 cache control) (ELF32 / flat)",
    "IBM 386SLC Windows PE32 (.EXE / .DLL)",
    "IBM 386SLC DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(ibm486slc2, "ibm486slc2",
    "IBM 486SLC2 / Blue Lightning (486 ISA + IBM RDMSR/WRMSR + INVD/WBINVD) (ELF32 / flat)",
    "IBM 486SLC2 / Blue Lightning Windows PE32 (.EXE / .DLL)",
    "IBM 486SLC2 / Blue Lightning DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(cyrix_mii, "cyrix-mii",
    "Cyrix 6x86MX / MII (P6 + MMX + Cyrix EMMI + SMM) (ELF32 / flat)",
    "Cyrix 6x86MX / MII Windows PE32 (.EXE / .DLL)",
    "Cyrix 6x86MX / MII DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(via_c3, "via-c3",
    "VIA C3 Nehemiah (P6 + MMX + SSE + PadLock RNG/ACE + Alternate Instruction Set) (ELF32 / flat)",
    "VIA C3 Nehemiah Windows PE32 (.EXE / .DLL)",
    "VIA C3 Nehemiah DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(via_c7, "via-c7",
    "VIA C7 Esther (P6 + MMX + SSE + PadLock RNG/ACE2/PHE/PMM) (ELF32 / flat)",
    "VIA C7 Esther Windows PE32 (.EXE / .DLL)",
    "VIA C7 Esther DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(via_nano, "via-nano",
    "VIA Nano Isaiah (P6 + MMX + SSE + PadLock RNG/ACE2/PHE/PMM) (ELF32 / flat)",
    "VIA Nano Isaiah Windows PE32 (.EXE / .DLL)",
    "VIA Nano Isaiah DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(kaixian, "kaixian",
    "Zhaoxin KaiXian KX-5000/6000/7000 (PadLock + GMI SM2/SM3/SM4 + PHE2/RNG2/XMODX) (ELF32 / flat)",
    "Zhaoxin KaiXian Windows PE32 (.EXE / .DLL)",
    "Zhaoxin KaiXian DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(athlon, "athlon",
    "AMD Athlon / Duron K7 (P6 + MMX + MMX extensions + 3DNow!+) (ELF32 / flat)",
    "AMD Athlon / Duron K7 Windows PE32 (.EXE / .DLL)",
    "AMD Athlon / Duron K7 DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(athlon_xp, "athlon-xp",
    "AMD Athlon 4 / XP / MP K7 (P6 + MMX + 3DNow!+ + SSE) (ELF32 / flat)",
    "AMD Athlon 4 / XP / MP K7 Windows PE32 (.EXE / .DLL)",
    "AMD Athlon 4 / XP / MP K7 DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(pentium4, "pentium4",
    "Intel Pentium 4 (Willamette / Northwood) P6 + MMX + SSE + SSE2 (ELF32 / flat)",
    "Intel Pentium 4 Windows PE32 (.EXE / .DLL)",
    "Intel Pentium 4 DOS/4GW LE (.EXE)")
DEFINE_IA32_TRIPLE(prescott, "prescott",
    "Intel Pentium 4 Prescott / Core Duo P6 + MMX + SSE + SSE2 + SSE3 (ELF32 / flat)",
    "Intel Pentium 4 Prescott Windows PE32 (.EXE / .DLL)",
    "Intel Pentium 4 Prescott DOS/4GW LE (.EXE)")
#undef DEFINE_IA32_TRIPLE

// ---- x86-64 ----
#define X64_COMMON_MACROS                                                                    \
    "__SGCC_X86_64__", "__x86_64__", "__x86_64", "__amd64__", "__amd64", \
    "__SIZEOF_INT__=4", "__SIZEOF_POINTER__=8", "__LITTLE_ENDIAN__=1"
static const char *const k_x64_elf_macros[] = {
    X64_COMMON_MACROS, "__LP64__", "_LP64", "__SIZEOF_LONG__=8", "__linux__", "__unix__",
    "__ELF__", NULL
};
static const char *const k_x64_pe_macros[] = {
    X64_COMMON_MACROS, "__SGCC_X86_64_PE__", "_WIN32", "_WIN64", "__WIN32__", "__WIN64__", "WIN32",
    "__PE__", "__SIZEOF_LONG__=4", NULL
};
#define X64_TARGET(nm, text, lsz, ext, mac, emit, build)                                     \
    {                                                                                        \
        .name = nm, .desc = text, .ptr_size = 8, .ptr_align = 8, .long_size = lsz,            \
        .long_align = lsz, .int_size = 4, .int_align = 4, .float_size = 4, .float_align = 4,  \
        .double_align = 8, .is_little_endian = true, .char_is_unsigned = false,               \
        .encode_fp64 = NULL, .out_ext = ext, .predef_macros = mac, .emit_file = emit,         \
        .emit_asm = NULL, .build_object = build                                               \
    }
#define X64_PAIR(nm, text)                                                                   \
    X64_TARGET(nm, text " (Linux ELF64)", 8, ".out", k_x64_elf_macros, x64_emit_elf, x64_build_object), \
    X64_TARGET(nm "-pe", text " (Windows PE32+ .EXE / .DLL)", 4, ".exe", k_x64_pe_macros, x64_emit_pe, NULL)
// 命令の組は sgcc_x86_64_cpu_bits（sgcc.h）が名前から決める
const sgcc_target_t g_sgcc_targets_x86_64[SGCC_X86_64_NTARGETS] = {
    X64_PAIR("x86-64", "x86-64 baseline, SSE2"),
    X64_PAIR("athlon64", "AMD Athlon 64 / Opteron (K8) x86-64 + SSE2 + 3DNow!"),
    X64_PAIR("k10", "AMD K10 (Phenom / Opteron) x86-64 + SSE3 + SSE4a + LZCNT/POPCNT"),
    X64_PAIR("bobcat", "AMD Bobcat x86-64 + SSSE3 + SSE4a + LZCNT/POPCNT"),
    X64_PAIR("bdver1", "AMD Bulldozer x86-64-v2 + SSE4a + LZCNT + AES (no AVX code)"),
    X64_PAIR("nocona", "Intel Pentium 4 EM64T / Pentium D x86-64 + SSE3"),
    X64_PAIR("core2", "Intel Core 2 (65 nm) x86-64 + SSSE3"),
    X64_PAIR("penryn", "Intel Core 2 (45 nm) x86-64 + SSE4.1"),
    X64_PAIR("nehalem", "Intel Core i7 (1st gen) x86-64-v2, SSE4.2 + POPCNT"),
    X64_PAIR("westmere", "Intel Westmere x86-64-v2 + AES + PCLMULQDQ"),
    X64_PAIR("x86-64-v2", "x86-64-v2, SSE4.2 + POPCNT + CMPXCHG16B"),
};

// ---- 6502 ----
static const char *const k_6502_predefs[] = {
    "__SGCC_6502__=1",
    "__6502__=1",
    "__CPM65__=1",
    "__SGCC_CPM65__=1",
    "__SIZEOF_INT__=2",
    "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=2",
    "__CHAR_UNSIGNED__=1",
    NULL
};

const sgcc_target_t g_sgcc_target_6502 = {
    .name = "6502",
    .desc = "MOS 6502/65C02 (CP/M-65 .COM; --cpu=6502|65c02)",
    .ptr_size = 2,
    .ptr_align = 2,
    .long_size = 4,
    .long_align = 2,
    .int_size = 2,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = true,
    .char_is_unsigned = true,
    .out_ext = ".com",
    .predef_macros = k_6502_predefs,
    .emit_file = t6502_emit_file,
    .emit_asm = NULL,
    .build_object = t6502_build_object,
};

// ---- Z80 ----
static const char *const k_z80_predefs[] = {
    "__SGCC_Z80__=1",
    "__Z80__=1",
    "__CPM80__=1",
    "__SGCC_CPM80__=1",
    "__SIZEOF_INT__=2",
    "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=2",
    "__CHAR_UNSIGNED__=1",
    NULL
};

const sgcc_target_t g_sgcc_target_z80 = {
    .name = "z80",
    .desc = "Zilog Z80 (CP/M-80 .COM)",
    .ptr_size = 2,
    .ptr_align = 2,
    .long_size = 4,
    .long_align = 2,
    .int_size = 2,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = true,
    .char_is_unsigned = true,
    .out_ext = ".com",
    .predef_macros = k_z80_predefs,
    .emit_file = tz80_emit_file,
    .emit_asm = NULL,
    .build_object = tz80_build_object,
};

// ---- 68000 ----
static const char *const k_68000_predefs[] = {
    "__SGCC_68000__=1",
    "__m68k__=1",
    "__M68000__=1",
    "__MC68000__=1",
    "__mc68000__=1",
    "__BIG_ENDIAN__=1",
    "__SIZEOF_SHORT__=2",
    "__SIZEOF_INT__=4",
    "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=4",
    "__CHAR_UNSIGNED__=1",
    NULL
};

const sgcc_target_t g_sgcc_target_68000 = {
    .name = "68000",
    .desc = "Motorola 68000 (flat image at 0x0000, big-endian)",
    .ptr_size = 4,
    .ptr_align = 2,
    .long_size = 4,
    .long_align = 2,
    .int_size = 4,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = false,
    .char_is_unsigned = true,
    .out_ext = ".bin",
    .predef_macros = k_68000_predefs,
    .emit_file = t68_emit_file,
    .emit_asm = NULL,
    .build_object = t68_build_object,
};

static const char *const k_68000_os9_predefs[] = {
    "__SGCC_68000__=1", "__m68k__=1", "__M68000__=1", "__MC68000__=1",
    "__mc68000__=1", "__BIG_ENDIAN__=1", "__SIZEOF_SHORT__=2",
    "__SIZEOF_INT__=4", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    "__CHAR_UNSIGNED__=1", "__SGCC_68000_OS9__=1", NULL
};
static const char *const k_68000_human_predefs[] = {
    "__SGCC_68000__=1", "__m68k__=1", "__M68000__=1", "__MC68000__=1",
    "__mc68000__=1", "__BIG_ENDIAN__=1", "__SIZEOF_SHORT__=2",
    "__SIZEOF_INT__=4", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    "__CHAR_UNSIGNED__=1", "__SGCC_68000_HUMAN__=1", NULL
};
static const char *const k_68000_cpm_predefs[] = {
    "__SGCC_68000__=1", "__m68k__=1", "__M68000__=1", "__MC68000__=1",
    "__mc68000__=1", "__BIG_ENDIAN__=1", "__SIZEOF_SHORT__=2",
    "__SIZEOF_INT__=4", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=4",
    "__CHAR_UNSIGNED__=1", "__SGCC_68000_CPM__=1", NULL
};

const sgcc_target_t g_sgcc_target_68000_os9 = {
    .name = "68000-os9",
    .desc = "Motorola 68000 OS-9/68K program module (4AFC, PIC)",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 4, .int_align = 2, .double_align = 2,
    .is_little_endian = false, .char_is_unsigned = true,
    .out_ext = ".os9", .predef_macros = k_68000_os9_predefs,
    .emit_file = t68_emit_file, .emit_asm = NULL,
    .build_object = t68_build_object,
};
const sgcc_target_t g_sgcc_target_68000_human = {
    .name = "68000-human",
    .desc = "Motorola 68000 Human68k .X executable",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 4, .int_align = 2, .double_align = 2,
    .is_little_endian = false, .char_is_unsigned = true,
    .out_ext = ".x", .predef_macros = k_68000_human_predefs,
    .emit_file = t68_emit_file, .emit_asm = NULL,
    .build_object = t68_build_object,
};
const sgcc_target_t g_sgcc_target_68000_cpm = {
    .name = "68000-cpm",
    .desc = "Motorola 68000 CP/M-68K .68K executable",
    .ptr_size = 4, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 4, .int_align = 2, .double_align = 2,
    .is_little_endian = false, .char_is_unsigned = true,
    .out_ext = ".68k", .predef_macros = k_68000_cpm_predefs,
    .emit_file = t68_emit_file, .emit_asm = NULL,
    .build_object = t68_build_object,
};

// ---- 6809 ----
#define M09_MACROS                                                                            \
    "__SGCC_6809__=1", "__6809__=1", "__MC6809__=1", "__M6809__=1", "__m6809__=1", "__BIG_ENDIAN__=1", \
    "__SIZEOF_SHORT__=2", "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4", "__SIZEOF_POINTER__=2"
static const char *const k_m09_flat_macros[] = {M09_MACROS, NULL};
static const char *const k_m09_os9_macros[] = {M09_MACROS, "__SGCC_6809_OS9__=1", "__OS9__=1", NULL};
#define M09_TARGET(nm, text, ex, mac)                                                         \
    {                                                                                         \
        .name = nm, .desc = text, .ptr_size = 2, .ptr_align = 1, .long_size = 4, .long_align = 1, \
        .int_size = 2, .int_align = 1, .float_size = 4, .float_align = 1, .double_align = 1,   \
        .is_little_endian = false, .char_is_unsigned = false, .encode_fp64 = NULL, .out_ext = ex, \
        .predef_macros = mac, .emit_file = m09_emit_file, .emit_asm = m09_emit_asm,            \
        .build_object = m09_build_object                                                      \
    }
const sgcc_target_t g_sgcc_target_6809 =
    M09_TARGET("6809", "Motorola MC6809 (flat image at $0000, big-endian)", ".689", k_m09_flat_macros);
const sgcc_target_t g_sgcc_target_6809_os9 =
    M09_TARGET("6809-os9", "Motorola MC6809 OS-9/6809 program module (87CD, PIC)", ".os9", k_m09_os9_macros);

// ---- VAX ----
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

// ---- Cray-1 ----
static const char *const k_cray1_predef[] = {
    "__CRAY1__=1",
    "__SGCC_CRAY1__=1",
    "__LP64__=1",
    "__SIZEOF_INT__=4",
    "__SIZEOF_LONG__=8",
    "__SIZEOF_POINTER__=8",
    "__SIZEOF_FLOAT__=8",
    "__SIZEOF_DOUBLE__=8",
    "__BYTE_ORDER__=4321",
    "__ORDER_BIG_ENDIAN__=4321",
    NULL
};

const sgcc_target_t g_sgcc_target_cray1 = {
    .name = "cray1",
    .desc = "Cray-1 64-bit supercomputer (LP64 big-endian) -> .cry",
    .ptr_size = 8,
    .ptr_align = 8,
    .long_size = 8,
    .long_align = 8,
    .int_size = 4,
    .int_align = 4,
    .float_size = 8,
    .float_align = 8,
    .double_align = 8,
    .is_little_endian = false,
    .char_is_unsigned = false,
    .encode_fp64 = double_to_cray1_fp,
    .out_ext = ".cry",
    .predef_macros = k_cray1_predef,
    .emit_file = tcray1_emit_file,
    .emit_asm = tcray1_emit_asm,
    .build_object = NULL,
};

// ---- AGC ----
static const char *const k_agc_predefs[] = {
    "__AGC__=1",
    "__SGCC_AGC__=1",
    "__APOLLO_AGC__=1",
    "__SIZEOF_INT__=2",
    "__SIZEOF_LONG__=2",
    "__SIZEOF_POINTER__=2",
    NULL
};

static const char *const k_agc_64k_predefs[] = {
    "__AGC__=1",
    "__AGC_64K__=1",
    "__SGCC_AGC__=1",
    "__APOLLO_AGC__=1",
    "__SIZEOF_INT__=2",
    "__SIZEOF_LONG__=2",
    "__SIZEOF_POINTER__=2",
    NULL
};

const sgcc_target_t g_sgcc_target_agc = {
    .name = "agc",
    .desc = "Apollo Guidance Computer Block II (15-bit 1's comp) -> .agc",
    .ptr_size = 2,
    .ptr_align = 2,
    .long_size = 2,
    .long_align = 2,
    .int_size = 2,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = false,
    .char_is_unsigned = false,
    .out_ext = ".agc",
    .predef_macros = k_agc_predefs,
    .emit_file = tagc_emit_file,
    .emit_asm = tagc_emit_asm,
    .build_object = NULL,
};

const sgcc_target_t g_sgcc_target_agc_64k = {
    .name = "agc-64k",
    .desc = "AGC Block II with 64K words of ROM and RAM (sgnano comrun only) -> .agc",
    .ptr_size = 2,
    .ptr_align = 2,
    .long_size = 2,
    .long_align = 2,
    .int_size = 2,
    .int_align = 2,
    .double_align = 2,
    .is_little_endian = false,
    .char_is_unsigned = false,
    .out_ext = ".agc",
    .predef_macros = k_agc_64k_predefs,
    .emit_file = tagc_emit_file,
    .emit_asm = tagc_emit_asm,
    .build_object = NULL,
};

// ---- System/370 ----
static const char *const k_s370_predefs[] = {
    "__S370__=1",
    "__S360__=1",
    "__SGCC_S370__=1",
    "__BIG_ENDIAN__=1",
    "__SIZEOF_INT__=4",
    "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=4",
    NULL
};

const sgcc_target_t g_sgcc_target_s370 = {
    .name = "s370",
    .desc = "IBM System/370 Model 168 (32-bit big-endian) -> .370",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .double_align = 8,
    .is_little_endian = false,
    .char_is_unsigned = false,
    .out_ext = ".370",
    .predef_macros = k_s370_predefs,
    .emit_file = ts370_emit_file,
    .emit_asm = ts370_emit_asm,
    .build_object = NULL,
};

// OS/360 のサービスだけで動く Object Deck（同じバックエンド）
static const char *const k_s370_os360_predefs[] = {
    "__S370__=1",
    "__S360__=1",
    "__SGCC_S370__=1",
    "__SGCC_OS360__=1",
    "__BIG_ENDIAN__=1",
    "__SIZEOF_INT__=4",
    "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=4",
    NULL
};

const sgcc_target_t g_sgcc_target_s370_os360 = {
    .name = "s370-os360",
    .desc = "IBM System/370, OS/360 or VM/370 CMS program -> .obj (Object Deck)",
    .ptr_size = 4,
    .ptr_align = 4,
    .long_size = 4,
    .long_align = 4,
    .int_size = 4,
    .int_align = 4,
    .double_align = 8,
    .is_little_endian = false,
    .char_is_unsigned = false,
    .out_ext = ".obj",
    .predef_macros = k_s370_os360_predefs,
    .emit_file = ts370_emit_file,
    .emit_asm = ts370_emit_asm,
    .build_object = NULL,
};
// 実行時の C のソース（target_s370_os.inc）
extern const char ts370_os360_src[];
const char *const g_sgcc_os360_src = ts370_os360_src;

// ---- HITAC 10 ----
static const char *const k_hitac10_predefs[] = {
    "__SGCC_HITAC10__=1", "__HITAC10__=1", "__BIG_ENDIAN__=1",
    "__SIZEOF_SHORT__=2", "__SIZEOF_INT__=2", "__SIZEOF_LONG__=4",
    "__SIZEOF_POINTER__=2", "__CHAR_UNSIGNED__=1", NULL
};
const sgcc_target_t g_sgcc_target_hitac10 = {
    .name = "hitac10",
    .desc = "Hitachi HITAC 10 (16-bit 32KW/64KB, big-endian H10X; --cpu=ext|basic)",
    .ptr_size = 2, .ptr_align = 2, .long_size = 4, .long_align = 2,
    .int_size = 2, .int_align = 2, .double_align = 2,
    .is_little_endian = false, .char_is_unsigned = true,
    .out_ext = ".bin", .predef_macros = k_hitac10_predefs,
    .emit_file = h10_emit_file, .emit_asm = h10_emit_asm, .build_object = h10_build_object,
};

// ---- リンカが呼ぶ、バックエンドの中の関数（sgcc_link.c へは sgcc_target.c が登録する）----
sgcc_m6809_rt_hook_fn sgcc_m6809_get_rt_hook(void) { return m09_link_rt; }
sgcc_vax_rt_hook_fn sgcc_vax_get_rt_hook(void) { return vx_link_rt; }
sgcc_x86_64_rt_hook_fn sgcc_x86_64_get_rt_hook(void) { return x64_link_rt; }
sgcc_i386_rt_hook_fn sgcc_i386_get_rt_hook(void) { return i386_link_rt_hook; }
const sgcc_h10_link_hooks_t g_sgcc_h10_link_hooks = {
    .is_builtin = h10_hook_is_builtin,
    .link_support = h10_hook_link_support,
    .disasm_word = h10_hook_disasm_word,
};
