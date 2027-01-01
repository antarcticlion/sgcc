// target_i386.c — 32-bit Intel 80386 (IA-32) + 80387 FPU backend for sgcc (MIT License)
// Supports:
//   --target=i386        Linux i386 static ELF32 executable / ELF32 .o (-c) / flat binary (--fmt=flat)
//   --target=i386-pe     Windows 32-bit PE32 .EXE / .DLL (stdcall, IAT, Export Table, .reloc)
//   --target=i386-dos32  DOS32 Linear Executable (LE .EXE for DOS/4GW & DOS/32A)
//   --fpu=387 (default)  Hardware 80387 x87 FPU
//   --fpu=none           Software floating point (sgcc_soft.c)

#include "sgcc.h"
#include "sgcc_link.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Target helpers ----
static int i386_k7_target(const sgcc_target_t *t) {
    if (t == &g_sgcc_target_athlon || t == &g_sgcc_target_athlon_pe || t == &g_sgcc_target_athlon_dos32)
        return SGCC_K7_ATHLON;
    if (t == &g_sgcc_target_athlon_xp || t == &g_sgcc_target_athlon_xp_pe || t == &g_sgcc_target_athlon_xp_dos32)
        return SGCC_K7_XP;
    return 0;
}
// --cpu があればそちらが優先
static int i386_k7_sub(const sgcc_target_t *t, const sgcc_opts_t *opts) {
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
static int i386_p4_sub(const sgcc_target_t *t, const sgcc_opts_t *opts) {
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
static int i386_k6_sub(const sgcc_target_t *t, const sgcc_opts_t *opts) {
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
static uint32_t i386_elf_cpu_code(const sgcc_target_t *t, const sgcc_opts_t *opts,
                                  int cpu_level, int k6_sub, bool has_mmx, bool has_sse) {
    if (i386_k7_sub(t, opts)) return has_sse ? 24u : 23u;
    if (i386_p4_sub(t, opts)) return 24u + (uint32_t)i386_p4_sub(t, opts); // 25 = Pentium 4、26 = Prescott
    if (sgcc_i386_has_zhaoxin_gmi(t, opts)) return 22u;
    if (sgcc_i386_padlock_level(t, opts) > 0) {
        const char *cn = (opts && opts->cpu_name) ? opts->cpu_name : "";
        if (t == &g_sgcc_target_via_nano || strcmp(cn, "via-nano") == 0 || strcmp(cn, "nano") == 0) return 21u;
        if (sgcc_i386_padlock_level(t, opts) >= 2) return 20u;
        return 19u;
    }
    if (sgcc_i386_has_cyrix_emmi(t, opts)) return 18u;
    if (sgcc_i386_has_ibm_msr(t, opts)) {
        const char *cn = (opts && opts->cpu_name) ? opts->cpu_name : "";
        if (strcmp(cn, "bluelightning") == 0 || strcmp(cn, "blue-lightning") == 0 || strcmp(cn, "486bl") == 0) return 17u;
        return (cpu_level >= 4) ? 16u : 15u;
    }
    if (sgcc_i386_has_ct386(t, opts)) return 14u;
    if (k6_sub == 5) return 13u;
    if (k6_sub == 4) return 12u;
    if (k6_sub == 3) return 11u;
    if (k6_sub == 2) return 10u;
    if (cpu_level >= 6) return has_sse ? 9u : (has_mmx ? 8u : 7u);
    if (cpu_level == 5) return has_mmx ? 6u : 5u;
    if (cpu_level == 4) return 4u;
    return 0u;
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

// ---- Output formats & sections ----
typedef enum {
    I386_FMT_ELF32 = 0,
    I386_FMT_FLAT,
    I386_FMT_PE32,
    I386_FMT_DOS32
} i386_fmt_t;

enum {
    I386_SEC_TEXT = 0,
    I386_SEC_RODATA = 1,
    I386_SEC_DATA = 2,
    I386_SEC_BSS = 3
};

enum {
    I386_FX_ABS32 = 0,
    I386_FX_REL32 = 1,
    I386_FX_IAT32 = 2
};

enum {
    R32_EAX = 0, R32_ECX = 1, R32_EDX = 2, R32_EBX = 3,
    R32_ESP = 4, R32_EBP = 5, R32_ESI = 6, R32_EDI = 7
};

enum {
    CC_O = 0x0, CC_NO = 0x1, CC_B = 0x2, CC_AE = 0x3,
    CC_E = 0x4, CC_NE = 0x5, CC_BE = 0x6, CC_A = 0x7,
    CC_S = 0x8, CC_NS = 0x9, CC_P = 0xA, CC_NP = 0xB,
    CC_L = 0xC, CC_GE = 0xD, CC_LE = 0xE, CC_G = 0xF
};

// ---- Growable byte buffer ----
typedef struct {
    uint8_t *data;
    uint32_t len, cap;
} i386_buf_t;

static void b_grow(i386_buf_t *b, uint32_t add) {
    if (b->len + add <= b->cap) return;
    uint32_t nc = b->cap ? b->cap * 2u : 256u;
    while (nc < b->len + add) nc *= 2u;
    b->data = (uint8_t *)realloc(b->data, nc);
    b->cap = nc;
}
static void b_u8(i386_buf_t *b, uint8_t v) {
    b_grow(b, 1);
    b->data[b->len++] = v;
}
static void b_u16(i386_buf_t *b, uint16_t v) {
    b_grow(b, 2);
    b->data[b->len++] = (uint8_t)(v & 0xFFu);
    b->data[b->len++] = (uint8_t)((v >> 8) & 0xFFu);
}
static void b_u32(i386_buf_t *b, uint32_t v) {
    b_grow(b, 4);
    b->data[b->len++] = (uint8_t)(v & 0xFFu);
    b->data[b->len++] = (uint8_t)((v >> 8) & 0xFFu);
    b->data[b->len++] = (uint8_t)((v >> 16) & 0xFFu);
    b->data[b->len++] = (uint8_t)((v >> 24) & 0xFFu);
}
static void b_bytes(i386_buf_t *b, const void *p, uint32_t n) {
    if (n == 0) return;
    b_grow(b, n);
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

// ---- Symbols, Fixups, Imports, Exports, Labels ----
typedef struct {
    char *name;
    int sec;
    uint32_t off;
    bool is_global;
} i386_sym_t;

typedef struct {
    uint32_t off;
    char *sym;
    int kind;
    int32_t addend;
} i386_fix_t;

typedef struct {
    int sec;
    uint32_t off;
    char *sym;
    int32_t addend;
} i386_grel_t;

typedef struct {
    char *key;    // lookup key (e.g. "__imp_ExitProcess" or C symbol name)
    char *dll;    // "KERNEL32.dll"
    char *sym;    // "ExitProcess"
    uint32_t iat_rva;
} i386_imp_t;

typedef struct {
    char *name;
    uint32_t addr;
    bool defined;
    uint32_t *patches;
    int npatch, cap_patch;
} i386_lbl_t;

typedef struct {
    uint32_t *breaks;
    int nb, capb;
    uint32_t *conts;
    int nc, capc;
    bool allow_cont;
} i386_loop_t;

typedef struct {
    const sgcc_node_t *node;
    uint32_t j_off;
} i386_sw_t;

typedef struct {
    const sgcc_unit_t *unit;
    sgcc_diag_t *diag;
    i386_fmt_t fmt;
    int cpu_level; // 3=386, 4=486, 5=Pentium/K6, 6=P6 (Pentium Pro/II/III/Cyrix/VIA/KaiXian)
    int k6_sub;    // 0=none, 2=k6-2, 3=k6-2+, 4=k6-3, 5=k6-3+
    uint32_t elf_cpu_code;
    bool is_486;
    bool has_mmx;
    bool has_sse;
    bool has_3dnow;
    bool has_3dnow_ext;
    int p4_sub;      // SGCC_P4_*（0 = SSE2 なし）
    bool has_mmxext; // SSE の整数部分（SSE 一般と、SSE のない初代 Athlon）
    bool has_ct386;
    bool has_ibm_msr;
    bool has_cyrix_emmi;
    int  padlock_level; // 0=none, 1=C3 Nehemiah, 2=C7/Nano/KaiXian
    bool has_zhaoxin_gmi;
    bool has_fpu;
    bool obj_mode;

    i386_buf_t code;
    i386_buf_t rodata;
    i386_buf_t data;
    uint32_t bss_len;

    i386_sym_t *syms;
    int nsym, cap_sym;

    i386_fix_t *fix;
    int nfix, cap_fix;

    i386_grel_t *grel;
    int ngrel, cap_grel;

    i386_imp_t *imps;
    int nimp, cap_imp;

    char **exps;
    int nexp, cap_exp;

    // Per-function state
    const sgcc_obj_t *cur_fn;
    int cur_va_off;
    int cur_param_bytes;
    bool cur_is_stdcall;
    int fp_depth;
    int fp_const_id;
    uint32_t *ret_patches;
    int nret, cap_ret;
    i386_lbl_t *lbls;
    int nlbl, cap_lbl;
    i386_loop_t loops[64];
    int nloop;
    i386_sw_t *swp;
    int nswp, cap_swp;
} i386_ctx_t;

static char *i386_strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static int i386_find_sym(const i386_ctx_t *c, const char *name) {
    for (int i = 0; i < c->nsym; i++) {
        if (strcmp(c->syms[i].name, name) == 0) return i;
    }
    return -1;
}

static void i386_def_sym(i386_ctx_t *c, const char *name, int sec, uint32_t off, bool is_global) {
    int idx = i386_find_sym(c, name);
    if (idx >= 0) {
        c->syms[idx].sec = sec;
        c->syms[idx].off = off;
        c->syms[idx].is_global = is_global;
        return;
    }
    if (c->nsym >= c->cap_sym) {
        c->cap_sym = c->cap_sym ? c->cap_sym * 2 : 64;
        c->syms = (i386_sym_t *)realloc(c->syms, (size_t)c->cap_sym * sizeof(i386_sym_t));
    }
    c->syms[c->nsym].name = i386_strdup(name);
    c->syms[c->nsym].sec = sec;
    c->syms[c->nsym].off = off;
    c->syms[c->nsym].is_global = is_global;
    c->nsym++;
}

static void i386_add_fixup(i386_ctx_t *c, uint32_t off, const char *sym, int kind, int32_t addend) {
    if (c->nfix >= c->cap_fix) {
        c->cap_fix = c->cap_fix ? c->cap_fix * 2 : 128;
        c->fix = (i386_fix_t *)realloc(c->fix, (size_t)c->cap_fix * sizeof(i386_fix_t));
    }
    c->fix[c->nfix].off = off;
    c->fix[c->nfix].sym = i386_strdup(sym);
    c->fix[c->nfix].kind = kind;
    c->fix[c->nfix].addend = addend;
    c->nfix++;
}

static void i386_add_grel(i386_ctx_t *c, int sec, uint32_t off, const char *sym, int32_t addend) {
    if (c->ngrel >= c->cap_grel) {
        c->cap_grel = c->cap_grel ? c->cap_grel * 2 : 32;
        c->grel = (i386_grel_t *)realloc(c->grel, (size_t)c->cap_grel * sizeof(i386_grel_t));
    }
    c->grel[c->ngrel].sec = sec;
    c->grel[c->ngrel].off = off;
    c->grel[c->ngrel].sym = i386_strdup(sym);
    c->grel[c->ngrel].addend = addend;
    c->ngrel++;
}

static int i386_find_import(const i386_ctx_t *c, const char *key) {
    for (int i = 0; i < c->nimp; i++) {
        if (strcmp(c->imps[i].key, key) == 0) return i;
    }
    return -1;
}

static void i386_ensure_import(i386_ctx_t *c, const char *key, const char *dll, const char *sym) {
    if (i386_find_import(c, key) >= 0) return;
    if (c->nimp >= c->cap_imp) {
        c->cap_imp = c->cap_imp ? c->cap_imp * 2 : 32;
        c->imps = (i386_imp_t *)realloc(c->imps, (size_t)c->cap_imp * sizeof(i386_imp_t));
    }
    c->imps[c->nimp].key = i386_strdup(key);
    c->imps[c->nimp].dll = i386_strdup(dll);
    c->imps[c->nimp].sym = i386_strdup(sym);
    c->imps[c->nimp].iat_rva = 0;
    c->nimp++;
}

static void i386_add_export(i386_ctx_t *c, const char *name) {
    for (int i = 0; i < c->nexp; i++) {
        if (strcmp(c->exps[i], name) == 0) return;
    }
    if (c->nexp >= c->cap_exp) {
        c->cap_exp = c->cap_exp ? c->cap_exp * 2 : 16;
        c->exps = (char **)realloc(c->exps, (size_t)c->cap_exp * sizeof(char *));
    }
    c->exps[c->nexp++] = i386_strdup(name);
}

static void i386_ctx_free(i386_ctx_t *c) {
    free(c->code.data);
    free(c->rodata.data);
    free(c->data.data);
    for (int i = 0; i < c->nsym; i++) free(c->syms[i].name);
    free(c->syms);
    for (int i = 0; i < c->nfix; i++) free(c->fix[i].sym);
    free(c->fix);
    for (int i = 0; i < c->ngrel; i++) free(c->grel[i].sym);
    free(c->grel);
    for (int i = 0; i < c->nimp; i++) {
        free(c->imps[i].key);
        free(c->imps[i].dll);
        free(c->imps[i].sym);
    }
    free(c->imps);
    for (int i = 0; i < c->nexp; i++) free(c->exps[i]);
    free(c->exps);
    free(c->ret_patches);
    for (int i = 0; i < c->nlbl; i++) {
        free(c->lbls[i].name);
        free(c->lbls[i].patches);
    }
    free(c->lbls);
    free(c->swp);
}

// ---- Low-level IA-32 instruction emitters ----
static void emit_modrm_disp(i386_buf_t *b, int reg, int base, int32_t disp) {
    if (disp == 0 && base != R32_EBP) {
        b_u8(b, (uint8_t)(((reg & 7) << 3) | (base & 7)));
        if (base == R32_ESP) b_u8(b, 0x24);
    } else if (disp >= -128 && disp <= 127) {
        b_u8(b, (uint8_t)(0x40u | ((reg & 7) << 3) | (base & 7)));
        if (base == R32_ESP) b_u8(b, 0x24);
        b_u8(b, (uint8_t)(disp & 0xFF));
    } else {
        b_u8(b, (uint8_t)(0x80u | ((reg & 7) << 3) | (base & 7)));
        if (base == R32_ESP) b_u8(b, 0x24);
        b_u32(b, (uint32_t)disp);
    }
}

static void i386_push_r(i386_buf_t *b, int r) { b_u8(b, (uint8_t)(0x50 + (r & 7))); }
static void i386_pop_r(i386_buf_t *b, int r)  { b_u8(b, (uint8_t)(0x58 + (r & 7))); }

static void i386_mov_r_imm(i386_buf_t *b, int r, uint32_t imm) {
    b_u8(b, (uint8_t)(0xB8 + (r & 7)));
    b_u32(b, imm);
}
static void i386_mov_rr(i386_buf_t *b, int dst, int src) {
    if (dst == src) return;
    b_u8(b, 0x89);
    b_u8(b, (uint8_t)(0xC0u | ((src & 7) << 3) | (dst & 7)));
}
static void i386_mov_r_rm(i386_buf_t *b, int dst, int base, int32_t disp) {
    b_u8(b, 0x8B);
    emit_modrm_disp(b, dst, base, disp);
}
static void i386_mov_rm_r(i386_buf_t *b, int base, int32_t disp, int src) {
    b_u8(b, 0x89);
    emit_modrm_disp(b, src, base, disp);
}
static void i386_lea_r_disp(i386_buf_t *b, int dst, int base, int32_t disp) {
    b_u8(b, 0x8D);
    emit_modrm_disp(b, dst, base, disp);
}

static void i386_alu_rr(i386_buf_t *b, uint8_t op, int dst, int src) {
    b_u8(b, op);
    b_u8(b, (uint8_t)(0xC0u | ((src & 7) << 3) | (dst & 7)));
}
static void i386_add_rr(i386_buf_t *b, int dst, int src) { i386_alu_rr(b, 0x01, dst, src); }
static void i386_or_rr(i386_buf_t *b, int dst, int src)  { i386_alu_rr(b, 0x09, dst, src); }
static void i386_and_rr(i386_buf_t *b, int dst, int src) { i386_alu_rr(b, 0x21, dst, src); }
static void i386_sub_rr(i386_buf_t *b, int dst, int src) { i386_alu_rr(b, 0x29, dst, src); }
static void i386_xor_rr(i386_buf_t *b, int dst, int src) { i386_alu_rr(b, 0x31, dst, src); }
static void i386_cmp_rr(i386_buf_t *b, int dst, int src) { i386_alu_rr(b, 0x39, dst, src); }

static void i386_alu_r_imm(i386_buf_t *b, int ext, int dst, int32_t imm) {
    if (imm >= -128 && imm <= 127) {
        b_u8(b, 0x83);
        b_u8(b, (uint8_t)(0xC0u | ((ext & 7) << 3) | (dst & 7)));
        b_u8(b, (uint8_t)(imm & 0xFF));
    } else {
        b_u8(b, 0x81);
        b_u8(b, (uint8_t)(0xC0u | ((ext & 7) << 3) | (dst & 7)));
        b_u32(b, (uint32_t)imm);
    }
}
static void i386_add_r_imm(i386_buf_t *b, int r, int32_t imm) {
    if (imm == 0) return;
    i386_alu_r_imm(b, 0, r, imm);
}
static void i386_sub_r_imm(i386_buf_t *b, int r, int32_t imm) {
    if (imm == 0) return;
    i386_alu_r_imm(b, 5, r, imm);
}
static void i386_cmp_r_imm(i386_buf_t *b, int r, int32_t imm) {
    i386_alu_r_imm(b, 7, r, imm);
}

static uint32_t i386_jmp_rel32(i386_buf_t *b) {
    b_u8(b, 0xE9);
    uint32_t pos = b->len;
    b_u32(b, 0);
    return pos;
}
static uint32_t i386_jcc_rel32(i386_buf_t *b, int cc) {
    b_u8(b, 0x0F);
    b_u8(b, (uint8_t)(0x80 + (cc & 0xF)));
    uint32_t pos = b->len;
    b_u32(b, 0);
    return pos;
}
static void i386_patch_rel32(i386_buf_t *b, uint32_t patch_pos, uint32_t target) {
    int32_t rel = (int32_t)(target - (patch_pos + 4u));
    b->data[patch_pos + 0] = (uint8_t)((uint32_t)rel & 0xFFu);
    b->data[patch_pos + 1] = (uint8_t)(((uint32_t)rel >> 8) & 0xFFu);
    b->data[patch_pos + 2] = (uint8_t)(((uint32_t)rel >> 16) & 0xFFu);
    b->data[patch_pos + 3] = (uint8_t)(((uint32_t)rel >> 24) & 0xFFu);
}

static void i386_setcc_eax(i386_buf_t *b, int cc) {
    b_u8(b, 0x0F); b_u8(b, (uint8_t)(0x90 + (cc & 0xF))); b_u8(b, 0xC0); // SETcc AL
    b_u8(b, 0x0F); b_u8(b, 0xB6); b_u8(b, 0xC0); // MOVZX EAX, AL
}

static void i386_call_sym(i386_ctx_t *c, const char *sym) {
    b_u8(&c->code, 0xE8);
    i386_add_fixup(c, c->code.len, sym, I386_FX_REL32, 0);
    b_u32(&c->code, 0);
}

static void i386_mov_r_sym_off(i386_ctx_t *c, int r, const char *sym, int32_t addend) {
    b_u8(&c->code, (uint8_t)(0xB8 + (r & 7)));
    i386_add_fixup(c, c->code.len, sym, I386_FX_ABS32, addend);
    b_u32(&c->code, 0);
}
#define i386_mov_r_sym(buf_ptr, r, sym) i386_mov_r_sym_off(c, (r), (sym), 0)

// Include runtime & format writers now that types and emitter primitives are defined
#include "target_i386_rt.inc"
#include "target_i386_fmt.inc"

// ---- Type classification helpers ----
static bool i386_is_hw_fp(const i386_ctx_t *c, const sgcc_type_t *t) {
    return c->has_fpu && t && (t->kind == TY_FLOAT || t->kind == TY_DOUBLE);
}

static bool i386_is_mem_ty(const i386_ctx_t *c, const sgcc_type_t *t) {
    if (!t) return false;
    if (t->kind == TY_STRUCT || t->kind == TY_UNION || t->kind == TY_ARRAY ||
        t->kind == TY_LLONG || t->kind == TY_COMPLEX) return true;
    if (!c->has_fpu && (t->kind == TY_FLOAT || t->kind == TY_DOUBLE)) return true;
    return false;
}

static int i386_fp_need(const i386_ctx_t *c, const sgcc_node_t *n) {
    if (!n || !c->has_fpu) return 0;
    if (n->kind == ND_NUM || n->kind == ND_VAR || n->kind == ND_DEREF ||
        n->kind == ND_MEMBER || n->kind == ND_CALL) {
        return i386_is_hw_fp(c, n->ty) ? 1 : 0;
    }
    int l = i386_fp_need(c, n->lhs);
    int r = i386_fp_need(c, n->rhs);
    int k = (l == r) ? (l + 1) : (l > r ? l : r);
    if (k == 0 && i386_is_hw_fp(c, n->ty)) k = 1;
    return k > 8 ? 8 : k;
}

// Add an 8-byte double or 4-byte float constant into .rodata and return its symbol
static const char *i386_add_fp_const(i386_ctx_t *c, double val, bool is_f32, char *buf, size_t cap) {
    while (c->rodata.len & (is_f32 ? 3u : 7u)) b_u8(&c->rodata, 0);
    uint32_t off = c->rodata.len;
    if (is_f32) {
        uint32_t bits = sgcc_f64_to_f32_bits(val);
        b_u32(&c->rodata, bits);
    } else {
        uint64_t bits = 0;
        memcpy(&bits, &val, 8);
        b_u32(&c->rodata, (uint32_t)(bits & 0xFFFFFFFFu));
        b_u32(&c->rodata, (uint32_t)(bits >> 32));
    }
    snprintf(buf, cap, ".Lfp_%d", c->fp_const_id++);
    i386_def_sym(c, buf, I386_SEC_RODATA, off, false);
    return buf;
}

// ---- Labels & Loops ----
static i386_lbl_t *i386_get_lbl(i386_ctx_t *c, const char *name) {
    for (int i = 0; i < c->nlbl; i++) {
        if (strcmp(c->lbls[i].name, name) == 0) return &c->lbls[i];
    }
    if (c->nlbl >= c->cap_lbl) {
        c->cap_lbl = c->cap_lbl ? c->cap_lbl * 2 : 16;
        c->lbls = (i386_lbl_t *)realloc(c->lbls, (size_t)c->cap_lbl * sizeof(i386_lbl_t));
    }
    i386_lbl_t *l = &c->lbls[c->nlbl++];
    memset(l, 0, sizeof(*l));
    l->name = i386_strdup(name);
    return l;
}

static void i386_emit_goto_lbl(i386_ctx_t *c, const char *name) {
    i386_lbl_t *l = i386_get_lbl(c, name);
    uint32_t p = i386_jmp_rel32(&c->code);
    if (l->defined) {
        i386_patch_rel32(&c->code, p, l->addr);
    } else {
        if (l->npatch >= l->cap_patch) {
            l->cap_patch = l->cap_patch ? l->cap_patch * 2 : 8;
            l->patches = (uint32_t *)realloc(l->patches, (size_t)l->cap_patch * sizeof(uint32_t));
        }
        l->patches[l->npatch++] = p;
    }
}

static void i386_define_lbl(i386_ctx_t *c, const char *name) {
    i386_lbl_t *l = i386_get_lbl(c, name);
    l->defined = true;
    l->addr = c->code.len;
    for (int i = 0; i < l->npatch; i++) {
        i386_patch_rel32(&c->code, l->patches[i], l->addr);
    }
    l->npatch = 0;
}

static void i386_loop_push(i386_ctx_t *c, bool allow_cont) {
    if (c->nloop < 64) {
        memset(&c->loops[c->nloop], 0, sizeof(i386_loop_t));
        c->loops[c->nloop].allow_cont = allow_cont;
        c->nloop++;
    }
}
static void i386_loop_add_break(i386_ctx_t *c, uint32_t patch) {
    if (c->nloop <= 0) return;
    i386_loop_t *lp = &c->loops[c->nloop - 1];
    if (lp->nb >= lp->capb) {
        lp->capb = lp->capb ? lp->capb * 2 : 8;
        lp->breaks = (uint32_t *)realloc(lp->breaks, (size_t)lp->capb * sizeof(uint32_t));
    }
    lp->breaks[lp->nb++] = patch;
}
static void i386_loop_add_cont(i386_ctx_t *c, uint32_t patch) {
    for (int i = c->nloop - 1; i >= 0; i--) {
        if (c->loops[i].allow_cont) {
            i386_loop_t *lp = &c->loops[i];
            if (lp->nc >= lp->capc) {
                lp->capc = lp->capc ? lp->capc * 2 : 8;
                lp->conts = (uint32_t *)realloc(lp->conts, (size_t)lp->capc * sizeof(uint32_t));
            }
            lp->conts[lp->nc++] = patch;
            return;
        }
    }
}
static void i386_loop_pop(i386_ctx_t *c, uint32_t break_tgt, uint32_t cont_tgt) {
    if (c->nloop <= 0) return;
    i386_loop_t *lp = &c->loops[--c->nloop];
    for (int i = 0; i < lp->nb; i++) i386_patch_rel32(&c->code, lp->breaks[i], break_tgt);
    for (int i = 0; i < lp->nc; i++) i386_patch_rel32(&c->code, lp->conts[i], cont_tgt);
    free(lp->breaks);
    free(lp->conts);
}

// ---- Forward declarations ----
static void gen_expr(i386_ctx_t *c, const sgcc_node_t *n);
static void gen_stmt(i386_ctx_t *c, const sgcc_node_t *n);

// ---- Memory load/store & FP conversions ----
static void i386_load_from_eax(i386_ctx_t *c, const sgcc_type_t *ty) {
    if (!ty) return;
    if (i386_is_mem_ty(c, ty) || ty->kind == TY_FUNC) return; // address stays in EAX
    if (i386_is_hw_fp(c, ty)) {
        if (ty->kind == TY_FLOAT) { b_u8(&c->code, 0xD9); b_u8(&c->code, 0x00); } // FLD dword [EAX]
        else                      { b_u8(&c->code, 0xDD); b_u8(&c->code, 0x00); } // FLD qword [EAX]
        c->fp_depth++;
        return;
    }
    int sz = ty->size;
    if (sz == 1) {
        if (ty->is_unsigned || ty->kind == TY_BOOL) {
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0x00); // MOVZX EAX, byte [EAX]
        } else {
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xBE); b_u8(&c->code, 0x00); // MOVSX EAX, byte [EAX]
        }
    } else if (sz == 2) {
        if (ty->is_unsigned) {
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB7); b_u8(&c->code, 0x00); // MOVZX EAX, word [EAX]
        } else {
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xBF); b_u8(&c->code, 0x00); // MOVSX EAX, word [EAX]
        }
    } else {
        b_u8(&c->code, 0x8B); b_u8(&c->code, 0x00); // MOV EAX, dword [EAX]
    }
}

// Store EAX into [ECX] according to scalar type `ty`
static void i386_store_eax_to_ecx(i386_ctx_t *c, const sgcc_type_t *ty) {
    if (!ty) return;
    if (ty->kind == TY_BOOL) {
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0); // TEST EAX, EAX
        i386_setcc_eax(&c->code, CC_NE);
    }
    int sz = ty->size;
    if (sz == 1) {
        b_u8(&c->code, 0x88); b_u8(&c->code, 0x01); // MOV [ECX], AL
    } else if (sz == 2) {
        b_u8(&c->code, 0x66); b_u8(&c->code, 0x89); b_u8(&c->code, 0x01); // MOV [ECX], AX
    } else {
        b_u8(&c->code, 0x89); b_u8(&c->code, 0x01); // MOV [ECX], EAX
    }
}

// Convert EAX (int/uint) to ST(0)
// 演算を符号なしで行う型か。4 バイト未満の型は、符号なしでも int に広がる
static bool i386_ty_u32(const sgcc_type_t *t) {
    return t && ((t->is_unsigned && t->size >= 4) || sgcc_ty_is_ptr_like(t));
}
static void i386_int_to_fp(i386_ctx_t *c, bool is_unsigned) {
    if (is_unsigned) {
        b_u8(&c->code, 0x6A); b_u8(&c->code, 0); // PUSH 0
        i386_push_r(&c->code, R32_EAX);          // PUSH EAX
        b_u8(&c->code, 0xDF); b_u8(&c->code, 0x2C); b_u8(&c->code, 0x24); // FILD qword [ESP]
        i386_add_r_imm(&c->code, R32_ESP, 8);
    } else {
        i386_push_r(&c->code, R32_EAX);
        b_u8(&c->code, 0xDB); b_u8(&c->code, 0x04); b_u8(&c->code, 0x24); // FILD dword [ESP]
        i386_add_r_imm(&c->code, R32_ESP, 4);
    }
    c->fp_depth++;
}

// Convert ST(0) to EAX (C99 truncation toward zero), popping ST(0)
static void i386_fp_to_int(i386_ctx_t *c, bool is_unsigned) {
    // Stack layout: [ESP+0]=old CW (2B), [ESP+2]=trunc CW (2B), [ESP+4]=result (4B or 8B)
    i386_sub_r_imm(&c->code, R32_ESP, is_unsigned ? 12 : 8);
    b_u8(&c->code, 0xD9); b_u8(&c->code, 0x3C); b_u8(&c->code, 0x24); // FNSTCW [ESP]
    // MOVZX EAX, WORD [ESP]; OR EAX, 0x0C00; MOV [ESP+2], AX
    b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB7); b_u8(&c->code, 0x04); b_u8(&c->code, 0x24);
    b_u8(&c->code, 0x0D); b_u32(&c->code, 0x0C00u); // OR EAX, 0x0C00
    b_u8(&c->code, 0x66); b_u8(&c->code, 0x89); b_u8(&c->code, 0x44); b_u8(&c->code, 0x24); b_u8(&c->code, 0x02);
    b_u8(&c->code, 0xD9); b_u8(&c->code, 0x6C); b_u8(&c->code, 0x24); b_u8(&c->code, 0x02); // FLDCW [ESP+2]
    if (is_unsigned) {
        b_u8(&c->code, 0xDF); b_u8(&c->code, 0x7C); b_u8(&c->code, 0x24); b_u8(&c->code, 0x04); // FISTP qword [ESP+4]
    } else {
        b_u8(&c->code, 0xDB); b_u8(&c->code, 0x5C); b_u8(&c->code, 0x24); b_u8(&c->code, 0x04); // FISTP dword [ESP+4]
    }
    b_u8(&c->code, 0xD9); b_u8(&c->code, 0x2C); b_u8(&c->code, 0x24); // FLDCW [ESP]
    i386_mov_r_rm(&c->code, R32_EAX, R32_ESP, 4);
    i386_add_r_imm(&c->code, R32_ESP, is_unsigned ? 12 : 8);
    c->fp_depth--;
}

static void i386_fp_pop_discard(i386_ctx_t *c) {
    b_u8(&c->code, 0xDD); b_u8(&c->code, 0xD8); // FSTP ST(0)
    if (c->fp_depth > 0) c->fp_depth--;
}

// Evaluate expression as 0/1 boolean into EAX (consumes ST(0) if HW FP)
static void gen_cond_eax(i386_ctx_t *c, const sgcc_node_t *e) {
    gen_expr(c, e);
    if (i386_is_hw_fp(c, e->ty)) {
        // Compare ST(0) != 0.0 (NaN is truthy!)
        b_u8(&c->code, 0xD9); b_u8(&c->code, 0xEE); // FLDZ
        if (c->cpu_level >= 6) {
            b_u8(&c->code, 0xDF); b_u8(&c->code, 0xE9); // FUCOMIP ST(0), ST(1) (P6 direct EFLAGS)
            b_u8(&c->code, 0xDD); b_u8(&c->code, 0xD8); // FSTP ST(0)
        } else {
            b_u8(&c->code, 0xDA); b_u8(&c->code, 0xE9); // FUCOMPP
            b_u8(&c->code, 0xDF); b_u8(&c->code, 0xE0); // FNSTSW AX
            b_u8(&c->code, 0x9E);                       // SAHF
        }
        if (c->fp_depth > 0) c->fp_depth--;
        // Truthy iff ZF=0 || PF=1
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0x95); b_u8(&c->code, 0xC0); // SETNE AL
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0x9A); b_u8(&c->code, 0xC1); // SETP CL
        b_u8(&c->code, 0x08); b_u8(&c->code, 0xC8);                       // OR AL, CL
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0xC0); // MOVZX EAX, AL
    } else {
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0); // TEST EAX, EAX
        i386_setcc_eax(&c->code, CC_NE);
    }
}

// True iff expression is pure & non-trapping (safe to evaluate eagerly for P6 CMOVcc)
static bool i386_is_cmov_safe(const i386_ctx_t *c, const sgcc_node_t *e) {
    if (!e) return false;
    if (i386_is_hw_fp(c, e->ty) || i386_is_mem_ty(c, e->ty)) return false;
    switch (e->kind) {
    case ND_NUM:
    case ND_VAR:
    case ND_ADDR:
        return true;
    case ND_CAST:
    case ND_NEG:
    case ND_BITNOT:
        return i386_is_cmov_safe(c, e->lhs);
    case ND_ADD: case ND_SUB: case ND_MUL:
    case ND_BITAND: case ND_BITOR: case ND_BITXOR:
    case ND_SHL: case ND_SHR:
        return i386_is_cmov_safe(c, e->lhs) && i386_is_cmov_safe(c, e->rhs);
    default:
        return false;
    }
}

// Compute address of lvalue `n` into EAX
static void gen_addr(i386_ctx_t *c, const sgcc_node_t *n) {
    switch (n->kind) {
    case ND_VAR:
        if (n->var->is_local) {
            i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->var->offset);
        } else {
            // If taking address of a Win32 imported function in PE32, ensure a JMP [IAT] thunk exists
            if (c->fmt == I386_FMT_PE32 && n->var->is_func &&
                (n->var->win16_flags & SGCC_W32_IMPORT) && n->var->import_mod && n->var->import_sym) {
                char thk[160], key[160];
                snprintf(thk, sizeof thk, "__thk_%s", n->var->name);
                snprintf(key, sizeof key, "__imp_%s", n->var->import_sym);
                i386_ensure_import(c, key, n->var->import_mod, n->var->import_sym);
                i386_mov_r_sym_off(c, R32_EAX, thk, 0);
            } else {
                i386_mov_r_sym_off(c, R32_EAX, n->var->name, 0);
            }
        }
        return;
    case ND_DEREF:
        gen_expr(c, n->lhs);
        return;
    case ND_MEMBER:
        gen_addr(c, n->lhs);
        if (n->member && n->member->offset != 0) {
            i386_add_r_imm(&c->code, R32_EAX, n->member->offset);
        }
        return;
    case ND_COMMA:
        gen_expr(c, n->lhs);
        if (i386_is_hw_fp(c, n->lhs->ty)) i386_fp_pop_discard(c);
        gen_addr(c, n->rhs);
        return;
    case ND_STMT_EXPR:
    case ND_CALL:
    case ND_ASSIGN:
    case ND_COND:
        // Expressions returning mem-type already yield their address in EAX
        gen_expr(c, n);
        return;
    default:
        sgcc_error(c->diag, NULL, n->line, "i386: not an lvalue (kind %d)", (int)n->kind);
        return;
    }
}

// ---- Inline Assembly (simple IA-32 subset) ----
static int i386_parse_reg32(const char *s, size_t len) {
    if (len > 0 && s[0] == '%') { s++; len--; }
    if (len != 3) return -1;
    char lo[4];
    for (int i = 0; i < 3; i++) lo[i] = (char)tolower((unsigned char)s[i]);
    lo[3] = 0;
    static const char *const k_r[8] = {"eax","ecx","edx","ebx","esp","ebp","esi","edi"};
    for (int i = 0; i < 8; i++) if (strcmp(lo, k_r[i]) == 0) return i;
    return -1;
}

// Vendor mnemonics with a fixed encoding (operands are implicit registers)
static bool i386_emit_vendor_mnemonic(i386_buf_t *b, const char *mn) {
    static const struct { const char *name; uint8_t len; uint8_t op[4]; } k_v[] = {
        // Chips & Technologies Super386. All but SCALL are SuperState V mode only; their operands are
        // defined in the separate SuperState V manual, so only the documented 2-byte opcode is emitted.
        {"scall",   3, {0x0F, 0x18, 0xC0}}, {"sret",    2, {0x0F, 0x19}},
        {"sresume", 2, {0x0F, 0x1A}},       {"svector", 2, {0x0F, 0x1B}},
        {"epic",    2, {0x0F, 0x1E}},       {"rarf1",   2, {0x0F, 0x3C}},
        {"rarf2",   2, {0x0F, 0x3D}},       {"rarf3",   2, {0x0F, 0x3E}},
        {"ltlb",    2, {0x0F, 0xF0}},       {"rct",     2, {0x0F, 0xF1}},
        {"wct",     2, {0x0F, 0xF2}},       {"rcd",     2, {0x0F, 0xF3}},
        {"wcd",     2, {0x0F, 0xF4}},       {"rtlbpa",  2, {0x0F, 0xF5}},
        {"rtlbla",  2, {0x0F, 0xF6}},       {"lcfg",    2, {0x0F, 0xF7}},
        {"scfg",    2, {0x0F, 0xF8}},       {"rgpr",    2, {0x0F, 0xF9}},
        {"rarf0",   2, {0x0F, 0xFA}},       {"rarfe",   2, {0x0F, 0xFB}},
        {"wgpr",    2, {0x0F, 0xFD}},       {"warfe",   2, {0x0F, 0xFE}},
        // Cyrix SMM, VIA C3 Alternate Instruction Set
        {"smint",   2, {0x0F, 0x38}},
        {"altinst", 2, {0x0F, 0x3F}},       {"jmpai",   2, {0x0F, 0x3F}},
        // VIA PadLock
        {"xstore",    3, {0x0F, 0xA7, 0xC0}},
        {"xcryptecb", 4, {0xF3, 0x0F, 0xA7, 0xC8}}, {"xcryptcbc", 4, {0xF3, 0x0F, 0xA7, 0xD0}},
        {"xcryptctr", 4, {0xF3, 0x0F, 0xA7, 0xD8}}, {"xcryptcfb", 4, {0xF3, 0x0F, 0xA7, 0xE0}},
        {"xcryptofb", 4, {0xF3, 0x0F, 0xA7, 0xE8}}, {"montmul",   4, {0xF3, 0x0F, 0xA6, 0xC0}},
        {"xsha1",     4, {0xF3, 0x0F, 0xA6, 0xC8}}, {"xsha256",   4, {0xF3, 0x0F, 0xA6, 0xD0}},
        // Zhaoxin PadLock extensions & GMI
        {"xsha384",   4, {0xF3, 0x0F, 0xA6, 0xD8}}, {"xsha512",   4, {0xF3, 0x0F, 0xA6, 0xE0}},
        {"montmul2",  4, {0xF3, 0x0F, 0xA6, 0xF0}}, {"xmodexp",   4, {0xF3, 0x0F, 0xA6, 0xF8}},
        {"xrng2",     4, {0xF3, 0x0F, 0xA7, 0xF8}}, {"sm2",       4, {0xF2, 0x0F, 0xA6, 0xC0}},
        {"ccs_hash",  4, {0xF3, 0x0F, 0xA6, 0xE8}}, {"ccs_sm3",   4, {0xF3, 0x0F, 0xA6, 0xE8}},
        {"sm3",       4, {0xF3, 0x0F, 0xA6, 0xE8}}, {"ccs_encrypt", 4, {0xF3, 0x0F, 0xA7, 0xF0}},
        {"ccs_sm4",   4, {0xF3, 0x0F, 0xA7, 0xF0}}, {"sm4",       4, {0xF3, 0x0F, 0xA7, 0xF0}},
    };
    for (size_t i = 0; i < sizeof k_v / sizeof k_v[0]; i++) {
        if (strcmp(mn, k_v[i].name) == 0) { b_bytes(b, k_v[i].op, k_v[i].len); return true; }
    }
    return false;
}

static void gen_inline_asm(i386_ctx_t *c, const char *text) {
    if (!text) return;
    const char *p = text;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ';') p++;
        if (!*p) break;
        const char *ls = p;
        while (*p && *p != '\n' && *p != ';') p++;
        const char *le = p;
        while (le > ls && (le[-1] == ' ' || le[-1] == '\t' || le[-1] == '\r')) le--;
        if (le == ls) continue;

        // Parse mnemonic
        const char *ms = ls;
        while (ms < le && *ms != ' ' && *ms != '\t') ms++;
        char mn[32];
        size_t ml = (size_t)(ms - ls);
        if (ml >= sizeof mn) ml = sizeof mn - 1;
        for (size_t i = 0; i < ml; i++) mn[i] = (char)tolower((unsigned char)ls[i]);
        mn[ml] = 0;
        const char *op = ms;
        while (op < le && (*op == ' ' || *op == '\t')) op++;

        if (strcmp(mn, "nop") == 0)      b_u8(&c->code, 0x90);
        else if (strcmp(mn, "ret") == 0) b_u8(&c->code, 0xC3);
        else if (strcmp(mn, "hlt") == 0) b_u8(&c->code, 0xF4);
        else if (strcmp(mn, "cli") == 0) b_u8(&c->code, 0xFA);
        else if (strcmp(mn, "sti") == 0) b_u8(&c->code, 0xFB);
        else if (strcmp(mn, "cld") == 0) b_u8(&c->code, 0xFC);
        else if (strcmp(mn, "std") == 0) b_u8(&c->code, 0xFD);
        else if (strcmp(mn, "cdq") == 0) b_u8(&c->code, 0x99);
        else if (strcmp(mn, "fninit") == 0) { b_u8(&c->code, 0xDB); b_u8(&c->code, 0xE3); }
        else if (strcmp(mn, "invd") == 0)   { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x08); }
        else if (strcmp(mn, "wbinvd") == 0) { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x09); }
        else if (strcmp(mn, "cpuid") == 0)  { b_u8(&c->code, 0x0F); b_u8(&c->code, 0xA2); }
        else if (strcmp(mn, "rdtsc") == 0)  { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x31); }
        else if (strcmp(mn, "rdpmc") == 0)  { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x33); }
        else if (strcmp(mn, "sysenter") == 0){ b_u8(&c->code, 0x0F); b_u8(&c->code, 0x34); }
        else if (strcmp(mn, "sysexit") == 0) { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x35); }
        else if (strcmp(mn, "ud2") == 0)    { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x0B); }
        else if (strcmp(mn, "emms") == 0)    { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x77); }
        else if (strcmp(mn, "femms") == 0)   { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x0E); }
        else if (strcmp(mn, "syscall") == 0) { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x05); }
        else if (strcmp(mn, "sysret") == 0)  { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x07); }
        else if (strcmp(mn, "rdmsr") == 0)   { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x32); }
        else if (strcmp(mn, "wrmsr") == 0)   { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x30); }
        else if (i386_emit_vendor_mnemonic(&c->code, mn)) { }
        else if (strcmp(mn, "sfence") == 0)  { b_u8(&c->code, 0x0F); b_u8(&c->code, 0xAE); b_u8(&c->code, 0xF8); }
        else if (strcmp(mn, "bswap") == 0) {
            int r = i386_parse_reg32(op, (size_t)(le - op));
            if (r >= 0) { b_u8(&c->code, 0x0F); b_u8(&c->code, (uint8_t)(0xC8 + r)); }
        }
        else if (strcmp(mn, "int") == 0) {
            if (op < le && *op == '$') op++;
            unsigned long v = strtoul(op, NULL, 0);
            b_u8(&c->code, 0xCD); b_u8(&c->code, (uint8_t)v);
        } else if (strcmp(mn, "push") == 0 || strcmp(mn, "pushl") == 0) {
            int r = i386_parse_reg32(op, (size_t)(le - op));
            if (r >= 0) i386_push_r(&c->code, r);
        } else if (strcmp(mn, "pop") == 0 || strcmp(mn, "popl") == 0) {
            int r = i386_parse_reg32(op, (size_t)(le - op));
            if (r >= 0) i386_pop_r(&c->code, r);
        } else if (strcmp(mn, ".byte") == 0 || strcmp(mn, "db") == 0) {
            const char *q = op;
            while (q < le) {
                while (q < le && (*q == ' ' || *q == '\t' || *q == ',')) q++;
                if (q >= le) break;
                char *endp = NULL;
                unsigned long v = strtoul(q, &endp, 0);
                if (endp == q) break;
                b_u8(&c->code, (uint8_t)v);
                q = endp;
            }
        } else if (strcmp(mn, ".long") == 0 || strcmp(mn, "dd") == 0) {
            const char *q = op;
            while (q < le) {
                while (q < le && (*q == ' ' || *q == '\t' || *q == ',')) q++;
                if (q >= le) break;
                char *endp = NULL;
                unsigned long v = strtoul(q, &endp, 0);
                if (endp == q) break;
                b_u32(&c->code, (uint32_t)v);
                q = endp;
            }
        }
    }
}

// ---- Function Call codegen ----
static const sgcc_obj_t *i386_find_global_obj(const i386_ctx_t *c, const char *name) {
    if (!c->unit || !name) return NULL;
    for (const sgcc_obj_t *g = c->unit->globals; g; g = g->next) {
        if (g->name && strcmp(g->name, name) == 0) return g;
    }
    return NULL;
}

// ---- SSE2 / SSE3（Pentium 4 以降）。命令の表は x86-64 と共用 ----
#include "x86_simd.inc"
static void i386_simd_op(i386_ctx_t *c, unsigned pfx, unsigned op, unsigned modrm) {
    if (pfx) b_u8(&c->code, (uint8_t)pfx);
    b_u8(&c->code, (uint8_t)(op >> 8));
    b_u8(&c->code, (uint8_t)op);
    b_u8(&c->code, (uint8_t)modrm);
}
static void i386_simd_ret(i386_ctx_t *c, const sgcc_node_t *n, unsigned op) { // op: 0F11 = MOVUPS、0F7F = MOVQ
    if (!n->ret_var) return;
    i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
    i386_simd_op(c, 0, op, 0x00);
}
static void i386_simd_two(i386_ctx_t *c, const sgcc_node_t *a, const sgcc_node_t *b) { // a = EAX、b = ECX
    gen_expr(c, b);
    i386_push_r(&c->code, R32_EAX);
    gen_expr(c, a);
    i386_pop_r(&c->code, R32_ECX);
}
// 扱わない名前（MMX・3DNow! など、前からある経路の分）は false
static bool i386_simd_sse2(i386_ctx_t *c, const sgcc_node_t *n, const char *fn) {
    const x64_simd_t *s = NULL;
    for (size_t i = 0; i < sizeof k_x64_simd / sizeof k_x64_simd[0]; i++)
        if (strcmp(k_x64_simd[i].name, fn) == 0) { s = &k_x64_simd[i]; break; }
    if (!s || s->w || s->kind == K_MSH || s->kind == K_3D1 || s->kind == K_3D2 || s->kind == K_R) return false;
    if (s->kind == K_MM && strcmp(fn, "paddq") != 0 && strcmp(fn, "psubq") != 0 && strcmp(fn, "pmuludq") != 0) return false;
    if (s->kind == K_MISC && s->sub != MI_PEXTRW128 && s->sub != MI_PINSRW128 && s->sub != MI_MASKMOVDQU &&
        s->sub != MI_MONITOR && s->sub != MI_MWAIT) return false;
    if (s->feat & ~((c->p4_sub >= SGCC_P4_SSE3) ? (unsigned)SGCC_X64_SSE3 : 0u)) {
        sgcc_error(c->diag, NULL, n->line, "'%s' requires %s", n->func_name,
                   s->feat == SGCC_X64_SSE3 ? "SSE3 (--target=prescott)" : "a newer CPU than this ia32 target");
        return true;
    }
    const sgcc_node_t *a = n->args, *b = a ? a->next : NULL, *d = b ? b->next : NULL;
    unsigned imm = 0;
    const sgcc_node_t *im = (s->kind == K_XXI || s->sub == MI_PINSRW128) ? d : b;
    const bool want_imm = s->kind == K_XXI || s->kind == K_XI || s->kind == K_XSB ||
                          (s->kind == K_MISC && (s->sub == MI_PEXTRW128 || s->sub == MI_PINSRW128));
    const bool one = s->kind == K_X || s->kind == K_IX || s->kind == K_P;
    if ((s->kind != K_ZERO && !a) || (!one && s->kind != K_ZERO && !b) || (want_imm && !im)) {
        sgcc_error(c->diag, NULL, n->line, "'%s': wrong number of arguments", n->func_name);
        return true;
    }
    if (want_imm) imm = simd_imm8(c->diag, n, im);
    switch ((x64_simd_kind_t)s->kind) {
    case K_XX:
    case K_XXI:
    case K_COMI:
        i386_simd_two(c, a, b);
        i386_simd_op(c, 0, 0x0F10, 0x00); // MOVUPS XMM0, [EAX]
        i386_simd_op(c, 0, 0x0F10, 0x09); // MOVUPS XMM1, [ECX]
        i386_simd_op(c, s->pfx, s->op, 0xC1);
        if (s->kind == K_COMI) { // 比べられない（NaN）ときは、≠ だけが真
            const bool ne = (s->sub == CC_NE);
            i386_simd_op(c, 0, 0x0F90u + s->sub, 0xC0);
            i386_simd_op(c, 0, ne ? 0x0F9A : 0x0F9B, 0xC1); // SETP / SETNP CL
            b_u8(&c->code, ne ? 0x08 : 0x20); b_u8(&c->code, 0xC8);
            i386_simd_op(c, 0, 0x0FB6, 0xC0);
            return true;
        }
        if (s->kind == K_XXI) b_u8(&c->code, (uint8_t)imm);
        break;
    case K_X:
    case K_XI:
    case K_XSB:
    case K_IX:
        gen_expr(c, a);
        if (s->kind == K_X && s->sub) { // LDDQU はメモリだけ
            i386_simd_op(c, s->pfx, s->op, 0x00);
            break;
        }
        i386_simd_op(c, 0, 0x0F10, 0x00);
        i386_simd_op(c, s->pfx, s->op, 0xC0u | (s->kind == K_XSB ? (unsigned)s->sub << 3 : 0u));
        if (s->kind == K_IX) return true;
        if (s->kind != K_X) b_u8(&c->code, (uint8_t)imm);
        break;
    case K_XSH:
    case K_XXR:
        i386_simd_two(c, a, b);
        i386_simd_op(c, 0, 0x0F10, 0x00);
        if (s->kind == K_XSH) i386_simd_op(c, 0x66, 0x0F6E, 0xC9); // MOVD XMM1, ECX
        i386_simd_op(c, s->pfx, s->op, 0xC1);
        break;
    case K_ST:
        i386_simd_two(c, a, b);
        i386_simd_op(c, 0, 0x0F10, 0x01);
        i386_simd_op(c, s->pfx, s->op, 0x00);
        return true;
    case K_STI:
        i386_simd_two(c, a, b);
        i386_simd_op(c, 0, s->op, 0x08);
        return true;
    case K_P:
        gen_expr(c, a);
        i386_simd_op(c, 0, s->op, (unsigned)s->sub << 3);
        return true;
    case K_ZERO:
        b_u8(&c->code, (uint8_t)(s->op >> 8));
        b_u8(&c->code, (uint8_t)s->op);
        if (s->sub) b_u8(&c->code, s->sub);
        return true;
    case K_MM:
        i386_simd_two(c, a, b);
        i386_simd_op(c, 0, 0x0F6F, 0x00); // MOVQ MM0, [EAX]
        i386_simd_op(c, 0, s->op, 0x01);
        i386_simd_ret(c, n, 0x0F7F);
        return true;
    default:
        if (s->sub == MI_PEXTRW128) {
            gen_expr(c, a);
            i386_simd_op(c, 0, 0x0F10, 0x00);
            i386_simd_op(c, 0x66, 0x0FC5, 0xC0);
            b_u8(&c->code, (uint8_t)(imm & 7u));
            return true;
        }
        if (s->sub == MI_PINSRW128) {
            i386_simd_two(c, a, b);
            i386_simd_op(c, 0, 0x0F10, 0x00);
            i386_simd_op(c, 0x66, 0x0FC4, 0xC1);
            b_u8(&c->code, (uint8_t)(imm & 7u));
            break;
        }
        if (s->sub == MI_MWAIT) {
            i386_simd_two(c, b, a);
            i386_simd_op(c, 0, 0x0F01, 0xC9);
            return true;
        }
        if (!d) {
            sgcc_error(c->diag, NULL, n->line, "'%s': wrong number of arguments", n->func_name);
            return true;
        }
        gen_expr(c, d);
        i386_push_r(&c->code, R32_EAX);
        i386_simd_two(c, a, b);
        if (s->sub == MI_MONITOR) { // EAX = 番地、ECX・EDX
            i386_pop_r(&c->code, R32_EDX);
            i386_simd_op(c, 0, 0x0F01, 0xC8);
            return true;
        }
        i386_simd_op(c, 0, 0x0F10, 0x00);
        i386_simd_op(c, 0, 0x0F10, 0x09);
        b_u8(&c->code, 0x87); b_u8(&c->code, 0x3C); b_u8(&c->code, 0x24); // XCHG EDI, [ESP]
        i386_simd_op(c, 0x66, 0x0FF7, 0xC1);
        i386_pop_r(&c->code, R32_EDI);
        return true;
    }
    i386_simd_ret(c, n, 0x0F11);
    return true;
}

static bool i386_need_mmxext(const i386_ctx_t *c, const sgcc_node_t *n) {
    if (c->has_mmxext) return true;
    sgcc_error(c->diag, NULL, n->line, "'%s' requires SSE or AMD MMX extensions (--target=pentium3 or athlon)",
               n->func_name);
    return false;
}

// ---- VIA PadLock (<viapadlock.h>) & Zhaoxin PadLock/GMI (<zhaoxingmi.h>) ----
// Every instruction takes its operands in fixed registers, so each intrinsic is one table row:
// argument i is loaded into regs[i], then `prep` runs, then `op` is emitted.
enum {
    PL_EAX0    = 1,  // EAX = 0: start a new hash / Montgomery multiplication (non-zero = resume)
    PL_RELOAD  = 2,  // PUSHFD; POPFD clears EFLAGS bit 30 so that key & control word are reloaded
    PL_SM3     = 4,  // EBX = 20h selects SM3
    PL_SCRATCH = 8,  // MONTMUL2/XMODEXP scratchpad header: 64-bit 0, then 64-bit operand size in bits
    PL_C3_ONLY = 16  // Alternate Instruction Set: absent from VIA C7 and later
};
typedef struct {
    const char *name;
    uint8_t level;   // required padlock_level (1=C3 Nehemiah, 2=C7/Nano/KaiXian, 3=Zhaoxin only)
    uint8_t nargs;
    int8_t regs[6];
    uint8_t op[4];
    uint8_t oplen;
    uint8_t prep;
} padlock_insn_t;
#define PL_XCRYPT_ECB {R32_EDI, R32_ESI, R32_EBX, R32_EDX, R32_ECX}          // dst, src, key, cw, blocks
#define PL_XCRYPT_IV  {R32_EDI, R32_ESI, R32_EBX, R32_EAX, R32_EDX, R32_ECX} // dst, src, key, iv, cw, blocks
#define PL_HASH       {R32_EDI, R32_ESI, R32_ECX}                            // digest, src, length
#define PL_BIGNUM     {R32_EDI, R32_EAX, R32_EBX, R32_EDX, R32_ESI, R32_ECX} // r, a, b, m, scratch, bits
static const padlock_insn_t k_padlock[] = {
    {"__via_altinst",    1, 1, {R32_EAX},          {0x0F, 0x3F},             2, PL_C3_ONLY}, // JMPAI EAX
    {"__via_xstore",     1, 2, {R32_EDI, R32_EDX}, {0x0F, 0xA7, 0xC0},       3, 0},
    {"__via_xcrypt_ecb", 1, 5, PL_XCRYPT_ECB,      {0xF3, 0x0F, 0xA7, 0xC8}, 4, PL_RELOAD},
    {"__via_xcrypt_cbc", 1, 6, PL_XCRYPT_IV,       {0xF3, 0x0F, 0xA7, 0xD0}, 4, PL_RELOAD},
    {"__via_xcrypt_ctr", 2, 6, PL_XCRYPT_IV,       {0xF3, 0x0F, 0xA7, 0xD8}, 4, PL_RELOAD},
    {"__via_xcrypt_cfb", 1, 6, PL_XCRYPT_IV,       {0xF3, 0x0F, 0xA7, 0xE0}, 4, PL_RELOAD},
    {"__via_xcrypt_ofb", 1, 6, PL_XCRYPT_IV,       {0xF3, 0x0F, 0xA7, 0xE8}, 4, PL_RELOAD},
    {"__via_xsha1",      2, 3, PL_HASH,            {0xF3, 0x0F, 0xA6, 0xC8}, 4, PL_EAX0},
    {"__via_xsha256",    2, 3, PL_HASH,            {0xF3, 0x0F, 0xA6, 0xD0}, 4, PL_EAX0},
    {"__via_montmul",    2, 2, {R32_ESI, R32_ECX}, {0xF3, 0x0F, 0xA6, 0xC0}, 4, PL_EAX0},
    {"__zx_xsha384",     3, 3, PL_HASH,            {0xF3, 0x0F, 0xA6, 0xD8}, 4, 0},
    {"__zx_xsha512",     3, 3, PL_HASH,            {0xF3, 0x0F, 0xA6, 0xE0}, 4, 0},
    {"__zx_montmul2",    3, 6, PL_BIGNUM,          {0xF3, 0x0F, 0xA6, 0xF0}, 4, PL_SCRATCH},
    {"__zx_xmodexp",     3, 6, PL_BIGNUM,          {0xF3, 0x0F, 0xA6, 0xF8}, 4, PL_SCRATCH},
    {"__zx_sm3",         3, 3, PL_HASH,            {0xF3, 0x0F, 0xA6, 0xE8}, 4, PL_EAX0 | PL_SM3},
    // dst, src, key, iv, ctrl, blocks
    {"__zx_sm4",         3, 6, {R32_EDI, R32_ESI, R32_EBX, R32_EDX, R32_EAX, R32_ECX},
                                                   {0xF3, 0x0F, 0xA7, 0xF0}, 4, 0},
};
#undef PL_XCRYPT_ECB
#undef PL_XCRYPT_IV
#undef PL_HASH
#undef PL_BIGNUM

static bool gen_padlock_call(i386_ctx_t *c, const sgcc_node_t *n) {
    i386_buf_t *b = &c->code;
    int nargs = 0;
    for (const sgcc_node_t *a = n->args; a; a = a->next) nargs++;

    // SM2 (func, regs): the registers used depend on the function, so they are passed in a struct
    // {eax, ebx, ecx, esi, edi}; EAX/ECX/EDI are written back and EDX (bit 6 = failure) is returned.
    if (strcmp(n->func_name, "__zx_sm2") == 0 && nargs == 2) {
        if (!c->has_zhaoxin_gmi) {
            sgcc_error(c->diag, NULL, n->line, "'%s' requires --target=kaixian", n->func_name);
            return true;
        }
        gen_expr(c, n->args);       i386_push_r(b, R32_EAX); // func
        gen_expr(c, n->args->next);                          // regs -> EAX
        i386_pop_r(b, R32_EDX);
        i386_push_r(b, R32_EBX); i386_push_r(b, R32_ESI); i386_push_r(b, R32_EDI);
        i386_push_r(b, R32_EAX);
        i386_mov_r_rm(b, R32_EBX, R32_EAX, 4);
        i386_mov_r_rm(b, R32_ECX, R32_EAX, 8);
        i386_mov_r_rm(b, R32_ESI, R32_EAX, 12);
        i386_mov_r_rm(b, R32_EDI, R32_EAX, 16);
        i386_mov_r_rm(b, R32_EAX, R32_EAX, 0);
        b_u8(b, 0xF2); b_u8(b, 0x0F); b_u8(b, 0xA6); b_u8(b, 0xC0); // SM2
        i386_pop_r(b, R32_EBX); // regs
        i386_mov_rm_r(b, R32_EBX, 0, R32_EAX);
        i386_mov_rm_r(b, R32_EBX, 8, R32_ECX);
        i386_mov_rm_r(b, R32_EBX, 16, R32_EDI);
        i386_mov_rr(b, R32_EAX, R32_EDX);
        i386_pop_r(b, R32_EDI); i386_pop_r(b, R32_ESI); i386_pop_r(b, R32_EBX);
        return true;
    }

    for (size_t i = 0; i < sizeof k_padlock / sizeof k_padlock[0]; i++) {
        const padlock_insn_t *pi = &k_padlock[i];
        if (strcmp(n->func_name, pi->name) != 0 || nargs != pi->nargs) continue;
        if (pi->level == 3 ? !c->has_zhaoxin_gmi : c->padlock_level < pi->level) {
            sgcc_error(c->diag, NULL, n->line, "'%s' requires --target=%s", n->func_name,
                       pi->level == 3 ? "kaixian" :
                       pi->level == 2 ? "via-c7|via-nano|kaixian" : "via-c3|via-c7|via-nano|kaixian");
            return true;
        }
        if ((pi->prep & PL_C3_ONLY) && c->padlock_level != 1) {
            sgcc_error(c->diag, NULL, n->line, "'%s' requires --target=via-c3 (removed in VIA C7 and later)",
                       n->func_name);
            return true;
        }
        i386_push_r(b, R32_EBX); i386_push_r(b, R32_ESI); i386_push_r(b, R32_EDI);
        for (const sgcc_node_t *a = n->args; a; a = a->next) {
            gen_expr(c, a);
            i386_push_r(b, R32_EAX);
        }
        for (int k = nargs - 1; k >= 0; k--) i386_pop_r(b, pi->regs[k]);
        if (pi->prep & PL_SCRATCH) {
            i386_push_r(b, R32_EAX);
            i386_xor_rr(b, R32_EAX, R32_EAX);
            i386_mov_rm_r(b, R32_ESI, 0, R32_EAX);
            i386_mov_rm_r(b, R32_ESI, 4, R32_EAX);
            i386_mov_rm_r(b, R32_ESI, 8, R32_ECX);
            i386_mov_rm_r(b, R32_ESI, 12, R32_EAX);
            i386_pop_r(b, R32_EAX);
        }
        if (pi->prep & PL_SM3) i386_mov_r_imm(b, R32_EBX, 0x20);
        if (pi->prep & PL_EAX0) i386_xor_rr(b, R32_EAX, R32_EAX);
        if (pi->prep & PL_RELOAD) { b_u8(b, 0x9C); b_u8(b, 0x9D); } // PUSHFD; POPFD
        b_bytes(b, pi->op, pi->oplen);
        i386_pop_r(b, R32_EDI); i386_pop_r(b, R32_ESI); i386_pop_r(b, R32_EBX);
        return true;
    }
    return false;
}

static void gen_call(i386_ctx_t *c, const sgcc_node_t *n) {
    // 1. Built-in __sgcc_va_start()
    if (n->func_name && strcmp(n->func_name, "__sgcc_va_start") == 0) {
        i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, c->cur_va_off);
        return;
    }
    // 2. Built-in alloca / __builtin_alloca
    if (n->func_name && (strcmp(n->func_name, "alloca") == 0 ||
                         strcmp(n->func_name, "__builtin_alloca") == 0) && n->args) {
        gen_expr(c, n->args);
        i386_add_r_imm(&c->code, R32_EAX, 3);
        b_u8(&c->code, 0x83); b_u8(&c->code, 0xE0); b_u8(&c->code, 0xFC); // AND EAX, ~3
        i386_sub_rr(&c->code, R32_ESP, R32_EAX);
        i386_mov_rr(&c->code, R32_EAX, R32_ESP);
        return;
    }
    // 2b. Built-in 80486 intrinsics: __builtin_bswap32 / __builtin_bswap16
    if (n->func_name && strcmp(n->func_name, "__builtin_bswap32") == 0 && n->args) {
        gen_expr(c, n->args);
        if (c->is_486) {
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xC8); // BSWAP EAX (80486+)
        } else {
            // 80386 fallback: ROL AX, 8; ROL EAX, 16; ROL AX, 8
            b_u8(&c->code, 0x66); b_u8(&c->code, 0xC1); b_u8(&c->code, 0xC0); b_u8(&c->code, 8);
            b_u8(&c->code, 0xC1); b_u8(&c->code, 0xC0); b_u8(&c->code, 16);
            b_u8(&c->code, 0x66); b_u8(&c->code, 0xC1); b_u8(&c->code, 0xC0); b_u8(&c->code, 8);
        }
        return;
    }
    if (n->func_name && strcmp(n->func_name, "__builtin_bswap16") == 0 && n->args) {
        gen_expr(c, n->args);
        b_u8(&c->code, 0x86); b_u8(&c->code, 0xC4);             // XCHG AL, AH
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB7); b_u8(&c->code, 0xC0); // MOVZX EAX, AX
        return;
    }
    // 2c. Built-in 80486 atomic intrinsics: __sync_fetch_and_add (LOCK XADD) & CAS (LOCK CMPXCHG)
    if (n->func_name && strcmp(n->func_name, "__sync_fetch_and_add") == 0 &&
        n->args && n->args->next) {
        gen_expr(c, n->args->next); // val
        i386_push_r(&c->code, R32_EAX);
        gen_expr(c, n->args);       // ptr -> EAX
        i386_mov_rr(&c->code, R32_ECX, R32_EAX);
        i386_pop_r(&c->code, R32_EAX);
        if (c->is_486) {
            // LOCK XADD [ECX], EAX -> returns old value in EAX
            b_u8(&c->code, 0xF0); b_u8(&c->code, 0x0F); b_u8(&c->code, 0xC1); b_u8(&c->code, 0x01);
        } else {
            i386_mov_r_rm(&c->code, R32_EDX, R32_ECX, 0);
            i386_add_rr(&c->code, R32_EAX, R32_EDX);
            i386_mov_rm_r(&c->code, R32_ECX, 0, R32_EAX);
            i386_mov_rr(&c->code, R32_EAX, R32_EDX);
        }
        return;
    }
    if (n->func_name &&
        (strcmp(n->func_name, "__sync_val_compare_and_swap") == 0 ||
         strcmp(n->func_name, "__sync_bool_compare_and_swap") == 0) &&
        n->args && n->args->next && n->args->next->next) {
        bool is_bool = (strcmp(n->func_name, "__sync_bool_compare_and_swap") == 0);
        bool is_cas64 = (n->args->ty && n->args->ty->kind == TY_PTR && n->args->ty->base &&
                         n->args->ty->base->kind == TY_LLONG);
        if (is_cas64) {
            if (c->cpu_level < 5) {
                sgcc_error(c->diag, NULL, n->line,
                           "64-bit compare-and-swap (CMPXCHG8B) requires Pentium (--target=i586 / --cpu=pentium)");
                return;
            }
            // Args from sgcc_soft.c: args=ptr, args->next=&old_ll, args->next->next=&new_ll
            gen_expr(c, n->args->next->next); // &new_ll
            i386_push_r(&c->code, R32_EAX);
            gen_expr(c, n->args->next);       // &old_ll
            i386_push_r(&c->code, R32_EAX);
            gen_expr(c, n->args);             // ptr
            i386_push_r(&c->code, R32_EAX);
            i386_push_r(&c->code, R32_EBX);
            i386_push_r(&c->code, R32_ESI);
            i386_push_r(&c->code, R32_EDI);
            // Stack: [ESP+0]=EDI, [ESP+4]=ESI, [ESP+8]=EBX, [ESP+12]=ptr, [ESP+16]=&old, [ESP+20]=&new
            i386_mov_r_rm(&c->code, R32_ESI, R32_ESP, 12);
            i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 16);
            i386_mov_r_rm(&c->code, R32_EAX, R32_EDI, 0);
            i386_mov_r_rm(&c->code, R32_EDX, R32_EDI, 4);
            i386_mov_r_rm(&c->code, R32_EDI, R32_ESP, 20);
            i386_mov_r_rm(&c->code, R32_EBX, R32_EDI, 0);
            i386_mov_r_rm(&c->code, R32_ECX, R32_EDI, 4);
            // LOCK CMPXCHG8B QWORD PTR [ESI] -> F0 0F C7 0E
            b_u8(&c->code, 0xF0); b_u8(&c->code, 0x0F); b_u8(&c->code, 0xC7); b_u8(&c->code, 0x0E);
            if (is_bool) {
                i386_setcc_eax(&c->code, CC_E);
            } else if (n->ret_var) {
                i386_lea_r_disp(&c->code, R32_ECX, R32_EBP, n->ret_var->offset);
                i386_mov_rm_r(&c->code, R32_ECX, 0, R32_EAX);
                i386_mov_rm_r(&c->code, R32_ECX, 4, R32_EDX);
                i386_mov_rr(&c->code, R32_EAX, R32_ECX);
            }
            i386_pop_r(&c->code, R32_EDI);
            i386_pop_r(&c->code, R32_ESI);
            i386_pop_r(&c->code, R32_EBX);
            i386_add_r_imm(&c->code, R32_ESP, 12);
            return;
        }
        gen_expr(c, n->args->next->next); // newval
        i386_push_r(&c->code, R32_EAX);
        gen_expr(c, n->args->next);       // oldval
        i386_push_r(&c->code, R32_EAX);
        gen_expr(c, n->args);             // ptr
        i386_mov_rr(&c->code, R32_ECX, R32_EAX);
        i386_pop_r(&c->code, R32_EAX);    // EAX = oldval
        i386_pop_r(&c->code, R32_EDX);    // EDX = newval
        if (c->is_486) {
            // LOCK CMPXCHG [ECX], EDX (if [ECX]==EAX then [ECX]=EDX, ZF=1; else EAX=[ECX], ZF=0)
            b_u8(&c->code, 0xF0); b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB1); b_u8(&c->code, 0x11);
            if (is_bool) i386_setcc_eax(&c->code, CC_E);
        } else {
            // 80386 fallback
            i386_push_r(&c->code, R32_EBX);
            i386_mov_r_rm(&c->code, R32_EBX, R32_ECX, 0);
            i386_cmp_rr(&c->code, R32_EBX, R32_EAX);
            uint32_t j_ne = i386_jcc_rel32(&c->code, CC_NE);
            i386_mov_rm_r(&c->code, R32_ECX, 0, R32_EDX);
            if (is_bool) i386_mov_r_imm(&c->code, R32_EAX, 1);
            uint32_t j_dn = i386_jmp_rel32(&c->code);
            i386_patch_rel32(&c->code, j_ne, c->code.len);
            if (is_bool) i386_xor_rr(&c->code, R32_EAX, R32_EAX);
            else         i386_mov_rr(&c->code, R32_EAX, R32_EBX);
            i386_patch_rel32(&c->code, j_dn, c->code.len);
            i386_pop_r(&c->code, R32_EBX);
        }
        return;
    }
    // 2d. Pentium (P5) intrinsics: RDTSC & CPUID
    if (n->func_name && (strcmp(n->func_name, "__builtin_ia32_rdtsc") == 0 ||
                         strcmp(n->func_name, "__rdtsc") == 0)) {
        if (c->cpu_level < 5) {
            sgcc_error(c->diag, NULL, n->line,
                       "RDTSC requires Pentium (--target=i586 / --cpu=pentium)");
            return;
        }
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0x31); // RDTSC -> EDX:EAX
        if (n->ret_var) {
            i386_lea_r_disp(&c->code, R32_ECX, R32_EBP, n->ret_var->offset);
            i386_mov_rm_r(&c->code, R32_ECX, 0, R32_EAX);
            i386_mov_rm_r(&c->code, R32_ECX, 4, R32_EDX);
            i386_mov_rr(&c->code, R32_EAX, R32_ECX);
        }
        return;
    }
    if (n->func_name && strcmp(n->func_name, "__sgcc_cpuid") == 0 &&
        n->args && n->args->next) {
        if (c->cpu_level < 4) {
            sgcc_error(c->diag, NULL, n->line,
                       "CPUID requires 486/Pentium (--target=i586 / --cpu=pentium)");
            return;
        }
        gen_expr(c, n->args->next); // regs4
        i386_push_r(&c->code, R32_EAX);
        gen_expr(c, n->args);       // leaf -> EAX
        i386_pop_r(&c->code, R32_ECX);
        i386_push_r(&c->code, R32_EBX);
        i386_push_r(&c->code, R32_EDI);
        i386_mov_rr(&c->code, R32_EDI, R32_ECX);
        i386_xor_rr(&c->code, R32_ECX, R32_ECX);
        b_u8(&c->code, 0x0F); b_u8(&c->code, 0xA2); // CPUID
        i386_mov_rm_r(&c->code, R32_EDI, 0, R32_EAX);
        i386_mov_rm_r(&c->code, R32_EDI, 4, R32_EBX);
        i386_mov_rm_r(&c->code, R32_EDI, 8, R32_ECX);
        i386_mov_rm_r(&c->code, R32_EDI, 12, R32_EDX);
        i386_pop_r(&c->code, R32_EDI);
        i386_pop_r(&c->code, R32_EBX);
        return;
    }
    // 2e. Pentium MMX (P55C) SIMD intrinsics (<mmintrin.h>)
    if (n->func_name && strncmp(n->func_name, "__builtin_ia32_", 15) == 0) {
        const char *mfn = n->func_name + 15;
        if (c->p4_sub > 0 && i386_simd_sse2(c, n, mfn)) return;
        if (strcmp(mfn, "emms") == 0) {
            if (!c->has_mmx) {
                sgcc_error(c->diag, NULL, n->line, "EMMS requires Pentium MMX (--target=pentium-mmx)");
                return;
            }
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x77); // EMMS
            return;
        }
        if (strcmp(mfn, "movd_to_mm") == 0 && n->args) {
            if (!c->has_mmx) {
                sgcc_error(c->diag, NULL, n->line, "MMX requires --target=pentium-mmx");
                return;
            }
            gen_expr(c, n->args);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6E); b_u8(&c->code, 0xC0); // MOVD MM0, EAX
            if (n->ret_var) {
                i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7F); b_u8(&c->code, 0x00); // MOVQ [EAX], MM0
            }
            return;
        }
        if (strcmp(mfn, "movd_from_mm") == 0 && n->args) {
            if (!c->has_mmx) {
                sgcc_error(c->diag, NULL, n->line, "MMX requires --target=pentium-mmx");
                return;
            }
            gen_expr(c, n->args); // EAX = &m64
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00); // MOVQ MM0, [EAX]
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7E); b_u8(&c->code, 0xC0); // MOVD EAX, MM0
            return;
        }
        // Binary MMX SIMD ops: op MM0, [ECX]
        static const struct { const char *name; uint8_t opc; } k_mmx_bin[] = {
            {"paddb", 0xFC}, {"paddw", 0xFD}, {"paddd", 0xFE},
            {"paddsb", 0xEC}, {"paddsw", 0xED}, {"paddusb", 0xDC}, {"paddusw", 0xDD},
            {"psubb", 0xF8}, {"psubw", 0xF9}, {"psubd", 0xFA},
            {"psubsb", 0xE8}, {"psubsw", 0xE9}, {"psubusb", 0xD8}, {"psubusw", 0xD9},
            {"pmullw", 0xD5}, {"pmulhw", 0xE5}, {"pmaddwd", 0xF5},
            {"pand", 0xDB}, {"pandn", 0xDF}, {"por", 0xEB}, {"pxor", 0xEF},
            {"pcmpeqb", 0x74}, {"pcmpeqw", 0x75}, {"pcmpeqd", 0x76},
            {"pcmpgtb", 0x64}, {"pcmpgtw", 0x65}, {"pcmpgtd", 0x66},
            {"packsswb", 0x63}, {"packssdw", 0x6B}, {"packuswb", 0x67},
            {"punpckhbw", 0x68}, {"punpckhwd", 0x69}, {"punpckhdq", 0x6A},
            {"punpcklbw", 0x60}, {"punpcklwd", 0x61}, {"punpckldq", 0x62},
        };
        for (size_t i = 0; i < sizeof(k_mmx_bin) / sizeof(k_mmx_bin[0]); i++) {
            if (strcmp(mfn, k_mmx_bin[i].name) == 0 && n->args && n->args->next) {
                if (!c->has_mmx) {
                    sgcc_error(c->diag, NULL, n->line,
                               "MMX intrinsic '%s' requires --target=pentium-mmx", n->func_name);
                    return;
                }
                gen_expr(c, n->args->next); // &b
                i386_push_r(&c->code, R32_EAX);
                gen_expr(c, n->args);       // &a
                i386_pop_r(&c->code, R32_ECX);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00); // MOVQ MM0, [EAX]
                b_u8(&c->code, 0x0F); b_u8(&c->code, k_mmx_bin[i].opc); b_u8(&c->code, 0x01); // OP MM0, [ECX]
                if (n->ret_var) {
                    i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7F); b_u8(&c->code, 0x00); // MOVQ [EAX], MM0
                }
                return;
            }
        }
        // Shift MMX ops: count in ECX -> MOVD MM1, ECX; OP MM0, MM1
        static const struct { const char *name; uint8_t opc; } k_mmx_sh[] = {
            {"psllw", 0xF1}, {"pslld", 0xF2}, {"psllq", 0xF3},
            {"psrlw", 0xD1}, {"psrld", 0xD2}, {"psrlq", 0xD3},
            {"psraw", 0xE1}, {"psrad", 0xE2},
        };
        for (size_t i = 0; i < sizeof(k_mmx_sh) / sizeof(k_mmx_sh[0]); i++) {
            if (strcmp(mfn, k_mmx_sh[i].name) == 0 && n->args && n->args->next) {
                if (!c->has_mmx) {
                    sgcc_error(c->diag, NULL, n->line,
                               "MMX intrinsic '%s' requires --target=pentium-mmx", n->func_name);
                    return;
                }
                gen_expr(c, n->args->next); // count
                i386_push_r(&c->code, R32_EAX);
                gen_expr(c, n->args);       // &a
                i386_pop_r(&c->code, R32_ECX);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00); // MOVQ MM0, [EAX]
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6E); b_u8(&c->code, 0xC9); // MOVD MM1, ECX
                b_u8(&c->code, 0x0F); b_u8(&c->code, k_mmx_sh[i].opc); b_u8(&c->code, 0xC1); // OP MM0, MM1
                if (n->ret_var) {
                    i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7F); b_u8(&c->code, 0x00); // MOVQ [EAX], MM0
                }
                return;
            }
        }
        // 2f. Pentium III SSE1 SIMD & SSE-MMX integer extension intrinsics (<xmmintrin.h>)
        if (strcmp(mfn, "sfence") == 0) {
            if (!i386_need_mmxext(c, n)) return;
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xAE); b_u8(&c->code, 0xF8);
            return;
        }
        if (strcmp(mfn, "prefetch") == 0 && n->args && n->args->next) {
            if (!i386_need_mmxext(c, n)) return;
            uint8_t hint = (uint8_t)(simd_imm8(c->diag, n, n->args->next) & 3u);
            gen_expr(c, n->args);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x18); b_u8(&c->code, (uint8_t)(hint << 3)); // PREFETCHh [EAX]
            return;
        }
        if (strcmp(mfn, "pmovmskb") == 0 && n->args) {
            if (!i386_need_mmxext(c, n)) return;
            gen_expr(c, n->args);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00); // MOVQ MM0, [EAX]
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xD7); b_u8(&c->code, 0xC0); // PMOVMSKB EAX, MM0
            return;
        }
        if (strcmp(mfn, "pshufw") == 0 && n->args && n->args->next) {
            if (!i386_need_mmxext(c, n)) return;
            uint8_t imm = (uint8_t)simd_imm8(c->diag, n, n->args->next);
            gen_expr(c, n->args);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x70); b_u8(&c->code, 0x00); b_u8(&c->code, imm); // PSHUFW MM0, [EAX], imm8
            if (n->ret_var) {
                i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7F); b_u8(&c->code, 0x00);
            }
            return;
        }
        if (strcmp(mfn, "pextrw") == 0 && n->args && n->args->next) {
            if (!i386_need_mmxext(c, n)) return;
            gen_expr(c, n->args);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00); // MOVQ MM0, [EAX]
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xC5); b_u8(&c->code, 0xC0); // PEXTRW EAX, MM0, imm8
            b_u8(&c->code, (uint8_t)(simd_imm8(c->diag, n, n->args->next) & 3u));
            return;
        }
        if (strcmp(mfn, "pinsrw") == 0 && n->args && n->args->next && n->args->next->next) {
            if (!i386_need_mmxext(c, n)) return;
            gen_expr(c, n->args->next);
            i386_push_r(&c->code, R32_EAX);
            gen_expr(c, n->args);
            i386_pop_r(&c->code, R32_ECX);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00); // MOVQ MM0, [EAX]
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xC4); b_u8(&c->code, 0xC1); // PINSRW MM0, ECX, imm8
            b_u8(&c->code, (uint8_t)(simd_imm8(c->diag, n, n->args->next->next) & 3u));
            if (n->ret_var) {
                i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7F); b_u8(&c->code, 0x00);
            }
            return;
        }
        if (strcmp(mfn, "movntq") == 0 && n->args && n->args->next) {
            if (!i386_need_mmxext(c, n)) return;
            gen_expr(c, n->args->next);
            i386_push_r(&c->code, R32_EAX);
            gen_expr(c, n->args);
            i386_pop_r(&c->code, R32_ECX);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x01); // MOVQ MM0, [ECX]
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xE7); b_u8(&c->code, 0x00); // MOVNTQ [EAX], MM0
            return;
        }
        if (strcmp(mfn, "maskmovq") == 0 && n->args && n->args->next && n->args->next->next) {
            if (!i386_need_mmxext(c, n)) return;
            gen_expr(c, n->args->next->next); // p
            i386_push_r(&c->code, R32_EAX);
            gen_expr(c, n->args->next);       // &mask
            i386_push_r(&c->code, R32_EAX);
            gen_expr(c, n->args);             // &a
            i386_pop_r(&c->code, R32_ECX);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00); // MOVQ MM0, [EAX]
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x09); // MOVQ MM1, [ECX]
            i386_pop_r(&c->code, R32_ECX);
            i386_push_r(&c->code, R32_EDI);
            i386_mov_rr(&c->code, R32_EDI, R32_ECX);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xF7); b_u8(&c->code, 0xC1); // MASKMOVQ MM0, MM1 -> [EDI]
            i386_pop_r(&c->code, R32_EDI);
            return;
        }
        static const struct { const char *name; uint8_t opc; } k_sse_mmx[] = {
            {"pavgb", 0xE0}, {"pavgw", 0xE3}, {"pmaxub", 0xDE}, {"pminub", 0xDA},
            {"pmaxsw", 0xEE}, {"pminsw", 0xEA}, {"pmulhuw", 0xE4}, {"psadbw", 0xF6},
        };
        for (size_t i = 0; i < sizeof(k_sse_mmx) / sizeof(k_sse_mmx[0]); i++) {
            if (strcmp(mfn, k_sse_mmx[i].name) == 0 && n->args && n->args->next) {
                if (!i386_need_mmxext(c, n)) return;
                gen_expr(c, n->args->next);
                i386_push_r(&c->code, R32_EAX);
                gen_expr(c, n->args);
                i386_pop_r(&c->code, R32_ECX);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00);
                b_u8(&c->code, 0x0F); b_u8(&c->code, k_sse_mmx[i].opc); b_u8(&c->code, 0x01);
                if (n->ret_var) {
                    i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7F); b_u8(&c->code, 0x00);
                }
                return;
            }
        }
        // Unary SSE1 packed/scalar float ops: sqrtps, rsqrtps, rcpps, sqrtss
        static const struct { const char *name; uint8_t opc; bool scalar; } k_sse_un[] = {
            {"sqrtps", 0x51, false}, {"rsqrtps", 0x52, false}, {"rcpps", 0x53, false},
            {"sqrtss", 0x51, true},
        };
        for (size_t i = 0; i < sizeof(k_sse_un) / sizeof(k_sse_un[0]); i++) {
            if (strcmp(mfn, k_sse_un[i].name) == 0 && n->args) {
                if (!c->has_sse) { sgcc_error(c->diag, NULL, n->line, "SSE requires --target=pentium3, athlon-xp, or pentium4"); return; }
                gen_expr(c, n->args);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x10); b_u8(&c->code, 0x00); // MOVUPS XMM0, [EAX]
                if (k_sse_un[i].scalar) b_u8(&c->code, 0xF3);
                b_u8(&c->code, 0x0F); b_u8(&c->code, k_sse_un[i].opc); b_u8(&c->code, 0xC0); // OP XMM0, XMM0
                if (n->ret_var) {
                    i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x11); b_u8(&c->code, 0x00); // MOVUPS [EAX], XMM0
                }
                return;
            }
        }
        // Binary SSE1 packed/scalar float ops
        static const struct { const char *name; uint8_t opc; bool scalar; } k_sse_bin[] = {
            {"addps", 0x58, false}, {"subps", 0x5C, false}, {"mulps", 0x59, false},
            {"divps", 0x5E, false}, {"minps", 0x5D, false}, {"maxps", 0x5F, false},
            {"andps", 0x54, false}, {"andnps", 0x55, false}, {"orps", 0x56, false},
            {"xorps", 0x57, false}, {"unpcklps", 0x14, false}, {"unpckhps", 0x15, false},
            {"addss", 0x58, true},  {"subss", 0x5C, true},  {"mulss", 0x59, true},
            {"divss", 0x5E, true},  {"minss", 0x5D, true},  {"maxss", 0x5F, true},
        };
        for (size_t i = 0; i < sizeof(k_sse_bin) / sizeof(k_sse_bin[0]); i++) {
            if (strcmp(mfn, k_sse_bin[i].name) == 0 && n->args && n->args->next) {
                if (!c->has_sse) { sgcc_error(c->diag, NULL, n->line, "SSE requires --target=pentium3, athlon-xp, or pentium4"); return; }
                gen_expr(c, n->args->next);
                i386_push_r(&c->code, R32_EAX);
                gen_expr(c, n->args);
                i386_pop_r(&c->code, R32_ECX);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x10); b_u8(&c->code, 0x00); // MOVUPS XMM0, [EAX]
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x10); b_u8(&c->code, 0x09); // MOVUPS XMM1, [ECX]
                if (k_sse_bin[i].scalar) b_u8(&c->code, 0xF3);
                b_u8(&c->code, 0x0F); b_u8(&c->code, k_sse_bin[i].opc); b_u8(&c->code, 0xC1); // OP XMM0, XMM1
                if (n->ret_var) {
                    i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x11); b_u8(&c->code, 0x00); // MOVUPS [EAX], XMM0
                }
                return;
            }
        }
        // Binary SSE1 + imm8 ops: shufps (0xC6) & cmpps (0xC2)
        if ((strcmp(mfn, "shufps") == 0 || strcmp(mfn, "cmpps") == 0) &&
            n->args && n->args->next && n->args->next->next) {
            if (!c->has_sse) { sgcc_error(c->diag, NULL, n->line, "SSE requires --target=pentium3, athlon-xp, or pentium4"); return; }
            uint8_t imm = (uint8_t)simd_imm8(c->diag, n, n->args->next->next);
            uint8_t opc = (strcmp(mfn, "shufps") == 0) ? 0xC6 : 0xC2;
            gen_expr(c, n->args->next);
            i386_push_r(&c->code, R32_EAX);
            gen_expr(c, n->args);
            i386_pop_r(&c->code, R32_ECX);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x10); b_u8(&c->code, 0x00);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x10); b_u8(&c->code, 0x09);
            b_u8(&c->code, 0x0F); b_u8(&c->code, opc);  b_u8(&c->code, 0xC1); b_u8(&c->code, imm);
            if (n->ret_var) {
                i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x11); b_u8(&c->code, 0x00);
            }
            return;
        }
        if (strcmp(mfn, "movmskps") == 0 && n->args) {
            if (!c->has_sse) { sgcc_error(c->diag, NULL, n->line, "SSE requires --target=pentium3, athlon-xp, or pentium4"); return; }
            gen_expr(c, n->args);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x10); b_u8(&c->code, 0x00);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x50); b_u8(&c->code, 0xC0); // MOVMSKPS EAX, XMM0
            return;
        }
        if (strcmp(mfn, "cvttss2si") == 0 && n->args) {
            if (!c->has_sse) { sgcc_error(c->diag, NULL, n->line, "SSE requires --target=pentium3, athlon-xp, or pentium4"); return; }
            gen_expr(c, n->args);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x10); b_u8(&c->code, 0x00);
            b_u8(&c->code, 0xF3); b_u8(&c->code, 0x0F); b_u8(&c->code, 0x2C); b_u8(&c->code, 0xC0); // CVTTSS2SI EAX, XMM0
            return;
        }
        if (strncmp(mfn, "comi", 4) == 0 && n->args && n->args->next) {
            int cc = -1;
            if (strcmp(mfn, "comieq_ss") == 0) cc = CC_E;
            else if (strcmp(mfn, "comilt_ss") == 0) cc = CC_B;
            else if (strcmp(mfn, "comile_ss") == 0) cc = CC_BE;
            else if (strcmp(mfn, "comigt_ss") == 0) cc = CC_A;
            else if (strcmp(mfn, "comige_ss") == 0) cc = CC_AE;
            if (cc >= 0) {
                if (!c->has_sse) { sgcc_error(c->diag, NULL, n->line, "SSE requires --target=pentium3, athlon-xp, or pentium4"); return; }
                gen_expr(c, n->args->next);
                i386_push_r(&c->code, R32_EAX);
                gen_expr(c, n->args);
                i386_pop_r(&c->code, R32_ECX);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x10); b_u8(&c->code, 0x00);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x10); b_u8(&c->code, 0x09);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x2F); b_u8(&c->code, 0xC1); // COMISS XMM0, XMM1
                b_u8(&c->code, 0x0F); b_u8(&c->code, (uint8_t)(0x90 + cc)); b_u8(&c->code, 0xC0);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x9B); b_u8(&c->code, 0xC1); // SETNP CL
                b_u8(&c->code, 0x20); b_u8(&c->code, 0xC8);                       // AND AL, CL
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0xC0); // MOVZX EAX, AL
                return;
            }
        }
        // 2g. AMD K6-2 / K6-2+ / K6-III 3DNow! & 3DNow!+ intrinsics (<mm3dnow.h>)
        if (strcmp(mfn, "femms") == 0) {
            if (!c->has_3dnow) { sgcc_error(c->diag, NULL, n->line, "FEMMS requires AMD 3DNow! (--target=k6-2/k6-2+/k6-3/athlon)"); return; }
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x0E);
            return;
        }
        if ((strcmp(mfn, "prefetch3d") == 0 || strcmp(mfn, "prefetchw3d") == 0) && n->args) {
            if (!c->has_3dnow) { sgcc_error(c->diag, NULL, n->line, "3DNow! PREFETCH requires --target=k6-2/k6-2+/k6-3/athlon"); return; }
            bool is_w = (strcmp(mfn, "prefetchw3d") == 0);
            gen_expr(c, n->args);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x0D); b_u8(&c->code, is_w ? 0x08 : 0x00); // PREFETCH[W] [EAX]
            return;
        }
        // Unary 3DNow! / 3DNow!+ (0F 0F 00 <suf>: OP MM0, [EAX])
        static const struct { const char *name; uint8_t suf; bool ext; } k_3dn_un[] = {
            {"pf2id",   0x1D, false}, {"pi2fd",  0x0D, false},
            {"pfrcp",   0x96, false}, {"pfrsqrt",0x97, false},
            {"pf2iw",   0x1C, true},  {"pi2fw",  0x0C, true},
            {"pswapd",  0xBB, true},
        };
        for (size_t i = 0; i < sizeof(k_3dn_un) / sizeof(k_3dn_un[0]); i++) {
            if (strcmp(mfn, k_3dn_un[i].name) == 0 && n->args) {
                if (k_3dn_un[i].ext ? !c->has_3dnow_ext : !c->has_3dnow) {
                    sgcc_error(c->diag, NULL, n->line, "3DNow!%s intrinsic '%s' requires --target=%s",
                               k_3dn_un[i].ext ? "+" : "", n->func_name,
                               k_3dn_un[i].ext ? "k6-2+ or athlon (or --cpu=k6-3+)" : "k6-2/k6-2+/k6-3/athlon");
                    return;
                }
                gen_expr(c, n->args); // &a in EAX
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x0F); b_u8(&c->code, 0x00); b_u8(&c->code, k_3dn_un[i].suf);
                if (n->ret_var) {
                    i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7F); b_u8(&c->code, 0x00); // MOVQ [EAX], MM0
                }
                return;
            }
        }
        // Binary 3DNow! / 3DNow!+ (MOVQ MM0, [EAX]; 0F 0F 01 <suf>: OP MM0, [ECX])
        static const struct { const char *name; uint8_t suf; bool ext; } k_3dn_bin[] = {
            {"pavgusb", 0xBF, false}, {"pfacc",    0xAE, false}, {"pfadd",   0x9E, false},
            {"pfcmpeq", 0xB0, false}, {"pfcmpge",  0x90, false}, {"pfcmpgt", 0xA0, false},
            {"pfmax",   0xA4, false}, {"pfmin",    0x94, false}, {"pfmul",   0xB4, false},
            {"pfrcpit1",0xA6, false}, {"pfrcpit2", 0xB6, false}, {"pfrsqit1",0xA7, false},
            {"pfsub",   0x9A, false}, {"pfsubr",   0xAA, false}, {"pmulhrw", 0xB7, false},
            {"pfnacc",  0x8A, true},  {"pfpnacc",  0x8E, true},
        };
        for (size_t i = 0; i < sizeof(k_3dn_bin) / sizeof(k_3dn_bin[0]); i++) {
            if (strcmp(mfn, k_3dn_bin[i].name) == 0 && n->args && n->args->next) {
                if (k_3dn_bin[i].ext ? !c->has_3dnow_ext : !c->has_3dnow) {
                    sgcc_error(c->diag, NULL, n->line, "3DNow!%s intrinsic '%s' requires --target=%s",
                               k_3dn_bin[i].ext ? "+" : "", n->func_name,
                               k_3dn_bin[i].ext ? "k6-2+ or athlon (or --cpu=k6-3+)" : "k6-2/k6-2+/k6-3/athlon");
                    return;
                }
                gen_expr(c, n->args->next); // &b
                i386_push_r(&c->code, R32_EAX);
                gen_expr(c, n->args);       // &a
                i386_pop_r(&c->code, R32_ECX);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00); // MOVQ MM0, [EAX]
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x0F); b_u8(&c->code, 0x01); b_u8(&c->code, k_3dn_bin[i].suf);
                if (n->ret_var) {
                    i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7F); b_u8(&c->code, 0x00); // MOVQ [EAX], MM0
                }
                return;
            }
        }
        // 2h. Cyrix 6x86MX / MII EMMI intrinsics (<cyrixmmx.h>)
        static const struct { const char *name; uint8_t opc; bool implied_dst; } k_emmi_bin[] = {
            {"paveb",    0x50, false}, {"paddsiw",  0x51, true},
            {"pmagw",    0x52, false}, {"psubsiw",  0x55, true},
            {"pmulhrwc", 0x59, false}, {"pmulhriw", 0x5D, true},
        };
        for (size_t i = 0; i < sizeof(k_emmi_bin) / sizeof(k_emmi_bin[0]); i++) {
            if (strcmp(mfn, k_emmi_bin[i].name) == 0 && n->args && n->args->next) {
                if (!c->has_cyrix_emmi) {
                    sgcc_error(c->diag, NULL, n->line, "Cyrix EMMI '%s' requires --target=cyrix-mii", n->func_name);
                    return;
                }
                gen_expr(c, n->args->next);
                i386_push_r(&c->code, R32_EAX);
                gen_expr(c, n->args);
                i386_pop_r(&c->code, R32_ECX);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00); // MOVQ MM0, [EAX]
                b_u8(&c->code, 0x0F); b_u8(&c->code, k_emmi_bin[i].opc); b_u8(&c->code, 0x01); // OP MM0, [ECX]
                if (n->ret_var) {
                    i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7F);
                    b_u8(&c->code, k_emmi_bin[i].implied_dst ? 0x08 : 0x00); // MOVQ [EAX], MM1 / MM0
                }
                return;
            }
        }
        static const struct { const char *name; uint8_t opc; bool res_mm1; } k_emmi_ter[] = {
            {"pdistib",  0x54, true},  {"pmachriw", 0x5E, true},
            {"pmvzb",    0x58, false}, {"pmvnzb",   0x5A, false},
            {"pmvlzb",   0x5B, false}, {"pmvgezb",  0x5C, false},
        };
        for (size_t i = 0; i < sizeof(k_emmi_ter) / sizeof(k_emmi_ter[0]); i++) {
            if (strcmp(mfn, k_emmi_ter[i].name) == 0 && n->args && n->args->next && n->args->next->next) {
                if (!c->has_cyrix_emmi) {
                    sgcc_error(c->diag, NULL, n->line, "Cyrix EMMI '%s' requires --target=cyrix-mii", n->func_name);
                    return;
                }
                gen_expr(c, n->args->next->next); // &arg2 (src / b)
                i386_push_r(&c->code, R32_EAX);
                gen_expr(c, n->args->next);       // &arg1 (dst / a)
                i386_push_r(&c->code, R32_EAX);
                gen_expr(c, n->args);             // &arg0 (acc / cond -> MM1)
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x08); // MOVQ MM1, [EAX]
                i386_pop_r(&c->code, R32_EAX);
                i386_pop_r(&c->code, R32_ECX);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x6F); b_u8(&c->code, 0x00); // MOVQ MM0, [EAX]
                b_u8(&c->code, 0x0F); b_u8(&c->code, k_emmi_ter[i].opc); b_u8(&c->code, 0x01); // OP MM0, [ECX]
                if (n->ret_var) {
                    i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x7F);
                    b_u8(&c->code, k_emmi_ter[i].res_mm1 ? 0x08 : 0x00);
                }
                return;
            }
        }
    }
    // 2i. Chips & Technologies Super386 (<ct386.h>), IBM SLC (<ibmslc.h>), Cyrix SMM, VIA PadLock, Zhaoxin GMI
    if (n->func_name && strncmp(n->func_name, "__ct_", 5) == 0) {
        const char *cf = n->func_name + 5;
        if (!c->has_ct386) { sgcc_error(c->diag, NULL, n->line, "C&T Super386 '%s' requires --target=ct386", n->func_name); return; }
        if (strcmp(cf, "scall") == 0 && n->args) {
            // SCALL r/m32: the operand holds the vector on entry and the result (-1 on failure) on exit
            gen_expr(c, n->args);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x18); b_u8(&c->code, 0xC0); // SCALL EAX
            return;
        }
        // SuperState V mode only (#UD in normal mode)
        uint8_t op2 = (strcmp(cf, "sret") == 0)    ? 0x19 :
                      (strcmp(cf, "sresume") == 0) ? 0x1A :
                      (strcmp(cf, "svector") == 0) ? 0x1B : 0;
        if (op2) { b_u8(&c->code, 0x0F); b_u8(&c->code, op2); return; }
    }
    if (n->func_name && strncmp(n->func_name, "__ibm_", 6) == 0) {
        const char *imf = n->func_name + 6;
        if (!c->has_ibm_msr) { sgcc_error(c->diag, NULL, n->line, "IBM SLC '%s' requires --target=ibm386slc|ibm486slc2", n->func_name); return; }
        if (strcmp(imf, "rdmsr") == 0 && n->args) {
            gen_expr(c, n->args);
            i386_mov_rr(&c->code, R32_ECX, R32_EAX);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x32); // RDMSR -> EDX:EAX
            if (n->ret_var) {
                i386_lea_r_disp(&c->code, R32_ECX, R32_EBP, n->ret_var->offset);
                b_u8(&c->code, 0x89); b_u8(&c->code, 0x01);             // MOV [ECX], EAX
                b_u8(&c->code, 0x89); b_u8(&c->code, 0x51); b_u8(&c->code, 0x04); // MOV [ECX+4], EDX
                i386_mov_rr(&c->code, R32_EAX, R32_ECX);
            }
            return;
        }
        if (strcmp(imf, "wrmsr") == 0 && n->args && n->args->next) {
            gen_expr(c, n->args->next); // &val (64-bit)
            i386_push_r(&c->code, R32_EAX);
            gen_expr(c, n->args);       // msr
            i386_mov_rr(&c->code, R32_ECX, R32_EAX);
            i386_push_r(&c->code, R32_ESI);
            // stack: [ESP]=saved ESI, [ESP+4]=&val
            b_u8(&c->code, 0x8B); b_u8(&c->code, 0x74); b_u8(&c->code, 0x24); b_u8(&c->code, 0x04); // MOV ESI, [ESP+4]
            b_u8(&c->code, 0x8B); b_u8(&c->code, 0x06);             // MOV EAX, [ESI]
            b_u8(&c->code, 0x8B); b_u8(&c->code, 0x56); b_u8(&c->code, 0x04); // MOV EDX, [ESI+4]
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x30);             // WRMSR
            i386_pop_r(&c->code, R32_ESI);
            i386_pop_r(&c->code, R32_ECX);
            return;
        }
        if (strcmp(imf, "invd") == 0 || strcmp(imf, "wbinvd") == 0) {
            if (c->cpu_level < 4) { sgcc_error(c->diag, NULL, n->line, "%s requires IBM 486SLC2 / Blue Lightning", n->func_name); return; }
            b_u8(&c->code, 0x0F); b_u8(&c->code, strcmp(imf, "invd") == 0 ? 0x08 : 0x09);
            return;
        }
    }
    if (n->func_name && strncmp(n->func_name, "__cyrix_", 8) == 0) {
        const char *cf = n->func_name + 8;
        if (!c->has_cyrix_emmi) { sgcc_error(c->diag, NULL, n->line, "Cyrix '%s' requires --target=cyrix-mii", n->func_name); return; }
        if (strcmp(cf, "smint") == 0) { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x38); return; }
        if (strcmp(cf, "rdshr") == 0) { b_u8(&c->code, 0x0F); b_u8(&c->code, 0x36); b_u8(&c->code, 0xC0); return; }
        if (strcmp(cf, "wrshr") == 0 && n->args) {
            gen_expr(c, n->args);
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x37); b_u8(&c->code, 0xC0);
            return;
        }
    }
    if (n->func_name && (strncmp(n->func_name, "__via_", 6) == 0 ||
                         strncmp(n->func_name, "__zx_", 5) == 0)) {
        if (gen_padlock_call(c, n)) return;
    }
    // 3. Hardware 80387 math intrinsics (sqrt/fabs/sin/cos and float variants) when not user-defined
    if (c->has_fpu && n->func_name && n->args && !n->args->next) {
        const char *fn = n->func_name;
        const char *base = (strncmp(fn, "__sgcc_std_", 11) == 0) ? (fn + 11) : fn;
        const sgcc_obj_t *uobj = i386_find_global_obj(c, fn);
        bool user_def = (uobj && uobj->is_defined && !uobj->is_soft_rt);
        uint8_t op2 = 0;
        bool is_f = false;
        if (!user_def) {
            if (strcmp(base, "sqrt") == 0)       op2 = 0xFA;
            else if (strcmp(base, "sqrtf") == 0) { op2 = 0xFA; is_f = true; }
            else if (strcmp(base, "fabs") == 0)  op2 = 0xE1;
            else if (strcmp(base, "fabsf") == 0) { op2 = 0xE1; is_f = true; }
            else if (strcmp(base, "sin") == 0)   op2 = 0xFE;
            else if (strcmp(base, "sinf") == 0)  { op2 = 0xFE; is_f = true; }
            else if (strcmp(base, "cos") == 0)   op2 = 0xFF;
            else if (strcmp(base, "cosf") == 0)  { op2 = 0xFF; is_f = true; }
        }
        if (op2 != 0) {
            gen_expr(c, n->args);
            if (!i386_is_hw_fp(c, n->args->ty)) {
                i386_int_to_fp(c, n->args->ty && n->args->ty->is_unsigned);
            }
            b_u8(&c->code, 0xD9);
            b_u8(&c->code, op2);
            if (is_f) {
                i386_sub_r_imm(&c->code, R32_ESP, 4);
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0x1C); b_u8(&c->code, 0x24);
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0x04); b_u8(&c->code, 0x24);
                i386_add_r_imm(&c->code, R32_ESP, 4);
            }
            return;
        }
    }

    // Spill any live x87 stack entries before evaluating args & calling
    int saved_fp = c->has_fpu ? c->fp_depth : 0;
    for (int i = 0; i < saved_fp; i++) {
        i386_sub_r_imm(&c->code, R32_ESP, 8);
        b_u8(&c->code, 0xDD); b_u8(&c->code, 0x1C); b_u8(&c->code, 0x24); // FSTP qword [ESP]
    }
    c->fp_depth = 0;

    // Determine callee type (for stdcall & FP parameter promotion)
    const sgcc_obj_t *callee_obj = n->func_name ? i386_find_global_obj(c, n->func_name) : NULL;
    const sgcc_type_t *ft = NULL;
    if (n->lhs && n->lhs->ty) {
        ft = (n->lhs->ty->kind == TY_PTR) ? n->lhs->ty->base : n->lhs->ty;
    } else if (callee_obj && callee_obj->ty) {
        ft = (callee_obj->ty->kind == TY_PTR) ? callee_obj->ty->base : callee_obj->ty;
    }
    bool is_stdcall = (ft && ft->is_stdcall) ||
                      (callee_obj && (callee_obj->win16_flags & SGCC_W32_STDCALL));
    bool is_direct = (n->func_name != NULL) &&
                     (!n->lhs || (n->lhs->kind == ND_VAR && n->lhs->var && n->lhs->var->is_func));
    bool is_pe_imp = (c->fmt == I386_FMT_PE32 && is_direct && callee_obj &&
                      (callee_obj->win16_flags & SGCC_W32_IMPORT) &&
                      callee_obj->import_mod && callee_obj->import_sym);

    // Collect args in array (args list is left-to-right; push right-to-left!)
    const sgcc_node_t *argv[64];
    int argc = 0;
    for (const sgcc_node_t *a = n->args; a && argc < 64; a = a->next) argv[argc++] = a;

    // For indirect calls, evaluate callee function pointer AFTER pushing args (or before and save)
    // Evaluating before and storing in a stack slot is safe only if we know its offset;
    // easier: push args right-to-left, then evaluate indirect fn ptr into EAX, then CALL EAX!
    // Wait: C doesn't mandate arg vs fn-ptr eval order, and evaluating fn-ptr after args keeps ESP clean!
    int pushed = 0;
    for (int i = argc - 1; i >= 0; i--) {
        const sgcc_node_t *a = argv[i];
        const sgcc_type_t *pt = (ft && ft->has_proto && i < ft->n_params && ft->param_tys)
                                ? ft->param_tys[i] : NULL;
        bool is_va_arg = (!ft || !ft->has_proto || i >= ft->n_params);
        if (i386_is_hw_fp(c, a->ty)) {
            gen_expr(c, a);
            if (!is_va_arg && pt && pt->kind == TY_FLOAT) {
                i386_sub_r_imm(&c->code, R32_ESP, 4);
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0x1C); b_u8(&c->code, 0x24); // FSTP dword [ESP]
                pushed += 4;
            } else {
                // double or promoted float (8 bytes)
                i386_sub_r_imm(&c->code, R32_ESP, 8);
                b_u8(&c->code, 0xDD); b_u8(&c->code, 0x1C); b_u8(&c->code, 0x24); // FSTP qword [ESP]
                pushed += 8;
            }
            if (c->fp_depth > 0) c->fp_depth--;
        } else {
            gen_expr(c, a);
            i386_push_r(&c->code, R32_EAX);
            pushed += 4;
        }
    }

    // Push hidden sret pointer (first arg = pushed last) when sgcc_soft.c assigned n->ret_var
    if (n->ret_var) {
        i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
        i386_push_r(&c->code, R32_EAX);
        pushed += 4;
    }

    if (is_pe_imp) {
        i386_emit_iat_call(c, callee_obj->import_mod, callee_obj->import_sym);
    } else if (is_direct) {
        i386_call_sym(c, n->func_name);
    } else {
        gen_expr(c, n->lhs);
        b_u8(&c->code, 0xFF); b_u8(&c->code, 0xD0); // CALL EAX
    }

    if (!is_stdcall && pushed > 0) {
        i386_add_r_imm(&c->code, R32_ESP, pushed);
    }

    if (n->ret_var) {
        i386_lea_r_disp(&c->code, R32_EAX, R32_EBP, n->ret_var->offset);
    }

    bool ret_fp = i386_is_hw_fp(c, n->ty);
    if (saved_fp > 0) {
        if (ret_fp) {
            // Save call return value at [ESP], restore saved_fp slots underneath, reload return value
            i386_sub_r_imm(&c->code, R32_ESP, 8);
            b_u8(&c->code, 0xDD); b_u8(&c->code, 0x1C); b_u8(&c->code, 0x24); // FSTP qword [ESP]
            for (int i = saved_fp - 1; i >= 0; i--) {
                // FLD qword [ESP + 8 + i*8]
                b_u8(&c->code, 0xDD);
                emit_modrm_disp(&c->code, 0, R32_ESP, 8 + i * 8);
            }
            b_u8(&c->code, 0xDD); b_u8(&c->code, 0x04); b_u8(&c->code, 0x24); // FLD qword [ESP]
            i386_add_r_imm(&c->code, R32_ESP, (saved_fp + 1) * 8);
            c->fp_depth = saved_fp + 1;
        } else {
            for (int i = 0; i < saved_fp; i++) {
                b_u8(&c->code, 0xDD); b_u8(&c->code, 0x04); b_u8(&c->code, 0x24); // FLD qword [ESP]
                i386_add_r_imm(&c->code, R32_ESP, 8);
            }
            c->fp_depth = saved_fp;
        }
    } else {
        c->fp_depth = ret_fp ? 1 : 0;
    }
}

// ---- Expression codegen ----
static void gen_expr(i386_ctx_t *c, const sgcc_node_t *n) {
    if (!n) return;
    switch (n->kind) {
    case ND_NUM:
        if (i386_is_hw_fp(c, n->ty)) {
            if (n->fval == 0.0 && !signbit(n->fval)) {
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0xEE); // FLDZ
            } else if (n->fval == 1.0) {
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0xE8); // FLD1
            } else {
                char nm[32];
                bool f32 = (n->ty->kind == TY_FLOAT);
                i386_add_fp_const(c, n->fval, f32, nm, sizeof nm);
                i386_mov_r_sym_off(c, R32_EAX, nm, 0);
                if (f32) { b_u8(&c->code, 0xD9); b_u8(&c->code, 0x00); }
                else     { b_u8(&c->code, 0xDD); b_u8(&c->code, 0x00); }
            }
            c->fp_depth++;
        } else {
            i386_mov_r_imm(&c->code, R32_EAX, (uint32_t)n->ival);
        }
        return;

    case ND_VAR:
        gen_addr(c, n);
        i386_load_from_eax(c, n->ty);
        return;

    case ND_ADDR:
        gen_addr(c, n->lhs);
        return;

    case ND_DEREF:
        gen_expr(c, n->lhs);
        i386_load_from_eax(c, n->ty);
        return;

    case ND_MEMBER:
        gen_addr(c, n);
        i386_load_from_eax(c, n->ty);
        return;

    case ND_ASSIGN: {
        // Fast & setjmp-safe path: if LHS is a plain variable, evaluate RHS first so no
        // temporary address sits on the stack across a setjmp() call!
        if (n->lhs->kind == ND_VAR && n->lhs->var &&
            !i386_is_hw_fp(c, n->ty) && !i386_is_mem_ty(c, n->ty)) {
            gen_expr(c, n->rhs);
            if (i386_is_hw_fp(c, n->rhs->ty)) {
                i386_fp_to_int(c, n->ty && n->ty->is_unsigned);
            }
            if (n->lhs->var->is_local) {
                i386_lea_r_disp(&c->code, R32_ECX, R32_EBP, n->lhs->var->offset);
            } else {
                i386_mov_r_sym_off(c, R32_ECX, n->lhs->var->name, 0);
            }
            i386_store_eax_to_ecx(c, n->ty);
            return;
        }
        gen_addr(c, n->lhs);
        i386_push_r(&c->code, R32_EAX);
        if (i386_is_hw_fp(c, n->ty)) {
            gen_expr(c, n->rhs);
            if (!i386_is_hw_fp(c, n->rhs->ty)) {
                i386_int_to_fp(c, n->rhs->ty && n->rhs->ty->is_unsigned);
            }
            i386_pop_r(&c->code, R32_ECX);
            if (n->ty->kind == TY_FLOAT) {
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0x19); // FSTP dword [ECX]
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0x01); // FLD dword [ECX]
            } else {
                b_u8(&c->code, 0xDD); b_u8(&c->code, 0x11); // FST qword [ECX]
            }
        } else if (i386_is_mem_ty(c, n->ty)) {
            gen_expr(c, n->rhs); // EAX = src addr
            i386_pop_r(&c->code, R32_ECX); // ECX = dst addr
            int sz = n->ty->size > 0 ? n->ty->size : 1;
            i386_push_r(&c->code, R32_ESI);
            i386_push_r(&c->code, R32_EDI);
            i386_mov_rr(&c->code, R32_EDI, R32_ECX);
            i386_mov_rr(&c->code, R32_ESI, R32_EAX);
            i386_mov_rr(&c->code, R32_EDX, R32_ECX);
            i386_mov_r_imm(&c->code, R32_ECX, (uint32_t)sz);
            b_u8(&c->code, 0xFC); // CLD
            b_u8(&c->code, 0xF3); b_u8(&c->code, 0xA4); // REP MOVSB
            i386_mov_rr(&c->code, R32_EAX, R32_EDX);
            i386_pop_r(&c->code, R32_EDI);
            i386_pop_r(&c->code, R32_ESI);
        } else {
            gen_expr(c, n->rhs);
            if (i386_is_hw_fp(c, n->rhs->ty)) {
                i386_fp_to_int(c, n->ty && n->ty->is_unsigned);
            }
            i386_pop_r(&c->code, R32_ECX);
            i386_store_eax_to_ecx(c, n->ty);
        }
        return;
    }

    case ND_COMMA:
        gen_expr(c, n->lhs);
        if (i386_is_hw_fp(c, n->lhs->ty)) i386_fp_pop_discard(c);
        gen_expr(c, n->rhs);
        return;

    case ND_NEG:
        gen_expr(c, n->lhs);
        if (i386_is_hw_fp(c, n->ty)) {
            b_u8(&c->code, 0xD9); b_u8(&c->code, 0xE0); // FCHS
        } else {
            b_u8(&c->code, 0xF7); b_u8(&c->code, 0xD8); // NEG EAX
        }
        return;

    case ND_BITNOT:
        gen_expr(c, n->lhs);
        b_u8(&c->code, 0xF7); b_u8(&c->code, 0xD0); // NOT EAX
        return;

    case ND_LOGNOT:
        gen_cond_eax(c, n->lhs);
        b_u8(&c->code, 0x83); b_u8(&c->code, 0xF0); b_u8(&c->code, 0x01); // XOR EAX, 1
        return;

    case ND_CAST: {
        const sgcc_type_t *from = n->lhs->ty;
        const sgcc_type_t *to = n->ty;
        gen_expr(c, n->lhs);
        if (!to || to->kind == TY_VOID) {
            if (i386_is_hw_fp(c, from)) i386_fp_pop_discard(c);
            return;
        }
        if (i386_is_mem_ty(c, to) || i386_is_mem_ty(c, from)) return;
        bool f_fp = i386_is_hw_fp(c, from);
        bool t_fp = i386_is_hw_fp(c, to);
        if (f_fp && t_fp) {
            if (to->kind == TY_FLOAT) {
                // Force single-precision IEEE-754 rounding
                i386_sub_r_imm(&c->code, R32_ESP, 4);
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0x1C); b_u8(&c->code, 0x24); // FSTP dword [ESP]
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0x04); b_u8(&c->code, 0x24); // FLD dword [ESP]
                i386_add_r_imm(&c->code, R32_ESP, 4);
            }
            return;
        }
        if (!f_fp && t_fp) {
            i386_int_to_fp(c, from && from->is_unsigned);
            if (to->kind == TY_FLOAT) {
                i386_sub_r_imm(&c->code, R32_ESP, 4);
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0x1C); b_u8(&c->code, 0x24);
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0x04); b_u8(&c->code, 0x24);
                i386_add_r_imm(&c->code, R32_ESP, 4);
            }
            return;
        }
        if (f_fp && !t_fp) {
            if (to->kind == TY_BOOL) {
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0xEE); // FLDZ
                if (c->cpu_level >= 6) {
                    b_u8(&c->code, 0xDF); b_u8(&c->code, 0xE9); // FUCOMIP ST(0), ST(1)
                    b_u8(&c->code, 0xDD); b_u8(&c->code, 0xD8); // FSTP ST(0)
                } else {
                    b_u8(&c->code, 0xDA); b_u8(&c->code, 0xE9); // FUCOMPP
                    b_u8(&c->code, 0xDF); b_u8(&c->code, 0xE0); // FNSTSW AX
                    b_u8(&c->code, 0x9E);
                }
                if (c->fp_depth > 0) c->fp_depth--;
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x95); b_u8(&c->code, 0xC0);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0x9A); b_u8(&c->code, 0xC1);
                b_u8(&c->code, 0x08); b_u8(&c->code, 0xC8);
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0xC0);
                return;
            }
            i386_fp_to_int(c, to->is_unsigned);
        }
        // Integer narrowing / bool cast
        if (to->kind == TY_BOOL) {
            b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
            i386_setcc_eax(&c->code, CC_NE);
        } else if (to->size == 1) {
            b_u8(&c->code, 0x0F); b_u8(&c->code, to->is_unsigned ? 0xB6 : 0xBE); b_u8(&c->code, 0xC0);
        } else if (to->size == 2) {
            b_u8(&c->code, 0x0F); b_u8(&c->code, to->is_unsigned ? 0xB7 : 0xBF); b_u8(&c->code, 0xC0);
        }
        return;
    }

    case ND_LOGAND: {
        gen_cond_eax(c, n->lhs);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_false = i386_jcc_rel32(&c->code, CC_E);
        gen_cond_eax(c, n->rhs);
        uint32_t j_end = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_false, c->code.len);
        i386_xor_rr(&c->code, R32_EAX, R32_EAX);
        i386_patch_rel32(&c->code, j_end, c->code.len);
        return;
    }
    case ND_LOGOR: {
        gen_cond_eax(c, n->lhs);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_true = i386_jcc_rel32(&c->code, CC_NE);
        gen_cond_eax(c, n->rhs);
        uint32_t j_end = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_true, c->code.len);
        i386_mov_r_imm(&c->code, R32_EAX, 1);
        i386_patch_rel32(&c->code, j_end, c->code.len);
        return;
    }
    case ND_COND: {
        // Pentium Pro (P6+): branchless CMOVNE for pure non-trapping integer ternary
        if (c->cpu_level >= 6 &&
            i386_is_cmov_safe(c, n->then_br) && i386_is_cmov_safe(c, n->else_br)) {
            gen_expr(c, n->else_br);
            i386_push_r(&c->code, R32_EAX); // false val
            gen_expr(c, n->then_br);
            i386_push_r(&c->code, R32_EAX); // true val
            gen_cond_eax(c, n->cond);
            b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0); // TEST EAX, EAX
            i386_pop_r(&c->code, R32_ECX);  // true val
            i386_pop_r(&c->code, R32_EAX);  // false val
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0x45); b_u8(&c->code, 0xC1); // CMOVNE EAX, ECX
            return;
        }
        gen_cond_eax(c, n->cond);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_else = i386_jcc_rel32(&c->code, CC_E);
        int d0 = c->fp_depth;
        gen_expr(c, n->then_br);
        int d_after = c->fp_depth;
        uint32_t j_end = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_else, c->code.len);
        c->fp_depth = d0;
        gen_expr(c, n->else_br);
        c->fp_depth = d_after;
        i386_patch_rel32(&c->code, j_end, c->code.len);
        return;
    }

    case ND_CALL:
        gen_call(c, n);
        return;

    case ND_STMT_EXPR: {
        for (const sgcc_node_t *s = n->body; s; s = s->next) {
            if (!s->next && s->kind == ND_EXPR_STMT) {
                gen_expr(c, s->lhs);
            } else {
                gen_stmt(c, s);
            }
        }
        return;
    }

    // ---- Binary ops (FP + Integer) ----
    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV:
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
        if (i386_is_hw_fp(c, n->lhs->ty) || i386_is_hw_fp(c, n->rhs->ty)) {
            gen_expr(c, n->lhs);
            if (!i386_is_hw_fp(c, n->lhs->ty)) {
                i386_int_to_fp(c, n->lhs->ty && n->lhs->ty->is_unsigned);
            }
            int rneed = i386_fp_need(c, n->rhs);
            bool spill = sgcc_has_call(n->rhs) || (c->fp_depth + rneed >= 7);
            if (spill) {
                i386_sub_r_imm(&c->code, R32_ESP, 8);
                b_u8(&c->code, 0xDD); b_u8(&c->code, 0x1C); b_u8(&c->code, 0x24); // FSTP qword [ESP]
                c->fp_depth--;
            }
            gen_expr(c, n->rhs);
            if (!i386_is_hw_fp(c, n->rhs->ty)) {
                i386_int_to_fp(c, n->rhs->ty && n->rhs->ty->is_unsigned);
            }
            if (spill) {
                b_u8(&c->code, 0xDD); b_u8(&c->code, 0x04); b_u8(&c->code, 0x24); // FLD qword [ESP]
                i386_add_r_imm(&c->code, R32_ESP, 8);
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0xC9); // FXCH ST(1) -> ST(1)=lhs, ST(0)=rhs
                c->fp_depth++;
            }
            // Now ST(1) = lhs, ST(0) = rhs
            if (n->kind == ND_ADD) {
                b_u8(&c->code, 0xDE); b_u8(&c->code, 0xC1); c->fp_depth--; // FADDP
            } else if (n->kind == ND_SUB) {
                b_u8(&c->code, 0xDE); b_u8(&c->code, 0xE9); c->fp_depth--; // FSUBP ST(1), ST(0)
            } else if (n->kind == ND_MUL) {
                b_u8(&c->code, 0xDE); b_u8(&c->code, 0xC9); c->fp_depth--; // FMULP
            } else if (n->kind == ND_DIV) {
                b_u8(&c->code, 0xDE); b_u8(&c->code, 0xF9); c->fp_depth--; // FDIVP ST(1), ST(0)
            } else {
                // Comparisons: FXCH ST(1) so ST(0)=lhs, ST(1)=rhs
                b_u8(&c->code, 0xD9); b_u8(&c->code, 0xC9);
                if (c->cpu_level >= 6) {
                    // P6 (Pentium Pro/II/III): direct-EFLAGS FUCOMIP ST(0), ST(1) + FSTP ST(0)
                    b_u8(&c->code, 0xDF); b_u8(&c->code, 0xE9);
                    b_u8(&c->code, 0xDD); b_u8(&c->code, 0xD8);
                } else {
                    b_u8(&c->code, 0xDA); b_u8(&c->code, 0xE9);
                    b_u8(&c->code, 0xDF); b_u8(&c->code, 0xE0);
                    b_u8(&c->code, 0x9E);
                }
                c->fp_depth -= 2;
                if (n->kind == ND_EQ) {
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x94); b_u8(&c->code, 0xC0); // SETE AL
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x9B); b_u8(&c->code, 0xC1); // SETNP CL
                    b_u8(&c->code, 0x20); b_u8(&c->code, 0xC8);                       // AND AL, CL
                } else if (n->kind == ND_NE) {
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x95); b_u8(&c->code, 0xC0); // SETNE AL
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x9A); b_u8(&c->code, 0xC1); // SETP CL
                    b_u8(&c->code, 0x08); b_u8(&c->code, 0xC8);                       // OR AL, CL
                } else if (n->kind == ND_LT) {
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x92); b_u8(&c->code, 0xC0); // SETB AL
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x9B); b_u8(&c->code, 0xC1); // SETNP CL
                    b_u8(&c->code, 0x20); b_u8(&c->code, 0xC8);                       // AND AL, CL
                } else { // ND_LE
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x96); b_u8(&c->code, 0xC0); // SETBE AL
                    b_u8(&c->code, 0x0F); b_u8(&c->code, 0x9B); b_u8(&c->code, 0xC1); // SETNP CL
                    b_u8(&c->code, 0x20); b_u8(&c->code, 0xC8);                       // AND AL, CL
                }
                b_u8(&c->code, 0x0F); b_u8(&c->code, 0xB6); b_u8(&c->code, 0xC0); // MOVZX EAX, AL
            }
            return;
        }
        // fall through to integer binary ops
        // FALLTHROUGH
    case ND_MOD: case ND_BITAND: case ND_BITOR: case ND_BITXOR:
    case ND_SHL: case ND_SHR: {
        gen_expr(c, n->lhs);
        i386_push_r(&c->code, R32_EAX);
        gen_expr(c, n->rhs);
        i386_mov_rr(&c->code, R32_ECX, R32_EAX);
        i386_pop_r(&c->code, R32_EAX); // EAX = lhs, ECX = rhs
        const bool uns = i386_ty_u32(n->lhs->ty) || i386_ty_u32(n->rhs->ty);
        switch (n->kind) {
        case ND_ADD:    i386_add_rr(&c->code, R32_EAX, R32_ECX); break;
        case ND_SUB:    i386_sub_rr(&c->code, R32_EAX, R32_ECX); break;
        case ND_MUL:
            b_u8(&c->code, 0x0F); b_u8(&c->code, 0xAF); b_u8(&c->code, 0xC1); // IMUL EAX, ECX
            break;
        case ND_DIV:
        case ND_MOD:
            if (uns) {
                i386_xor_rr(&c->code, R32_EDX, R32_EDX);
                b_u8(&c->code, 0xF7); b_u8(&c->code, 0xF1); // DIV ECX
            } else {
                b_u8(&c->code, 0x99);                       // CDQ
                b_u8(&c->code, 0xF7); b_u8(&c->code, 0xF9); // IDIV ECX
            }
            if (n->kind == ND_MOD) i386_mov_rr(&c->code, R32_EAX, R32_EDX);
            break;
        case ND_BITAND: i386_and_rr(&c->code, R32_EAX, R32_ECX); break;
        case ND_BITOR:  i386_or_rr(&c->code, R32_EAX, R32_ECX); break;
        case ND_BITXOR: i386_xor_rr(&c->code, R32_EAX, R32_ECX); break;
        case ND_SHL:    b_u8(&c->code, 0xD3); b_u8(&c->code, 0xE0); break; // SHL EAX, CL
        case ND_SHR:
            b_u8(&c->code, 0xD3);
            b_u8(&c->code, i386_ty_u32(n->lhs->ty) ? 0xE8 : 0xF8); // SHR/SAR EAX, CL
            break;
        case ND_EQ:
            i386_cmp_rr(&c->code, R32_EAX, R32_ECX);
            i386_setcc_eax(&c->code, CC_E);
            break;
        case ND_NE:
            i386_cmp_rr(&c->code, R32_EAX, R32_ECX);
            i386_setcc_eax(&c->code, CC_NE);
            break;
        case ND_LT:
            i386_cmp_rr(&c->code, R32_EAX, R32_ECX);
            i386_setcc_eax(&c->code, uns ? CC_B : CC_L);
            break;
        case ND_LE:
            i386_cmp_rr(&c->code, R32_EAX, R32_ECX);
            i386_setcc_eax(&c->code, uns ? CC_BE : CC_LE);
            break;
        default: break;
        }
        return;
    }

    default:
        sgcc_error(c->diag, NULL, n->line, "i386: unsupported expression node %d", (int)n->kind);
        return;
    }
}

// ---- Statement codegen ----
static void gen_stmt(i386_ctx_t *c, const sgcc_node_t *n) {
    if (!n) return;
    switch (n->kind) {
    case ND_BLOCK:
        for (const sgcc_node_t *s = n->body; s; s = s->next) gen_stmt(c, s);
        return;
    case ND_EXPR_STMT:
        if (n->lhs) {
            gen_expr(c, n->lhs);
            if (i386_is_hw_fp(c, n->lhs->ty)) i386_fp_pop_discard(c);
        }
        return;
    case ND_IF: {
        gen_cond_eax(c, n->cond);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_else = i386_jcc_rel32(&c->code, CC_E);
        gen_stmt(c, n->then_br);
        if (n->else_br) {
            uint32_t j_end = i386_jmp_rel32(&c->code);
            i386_patch_rel32(&c->code, j_else, c->code.len);
            gen_stmt(c, n->else_br);
            i386_patch_rel32(&c->code, j_end, c->code.len);
        } else {
            i386_patch_rel32(&c->code, j_else, c->code.len);
        }
        return;
    }
    case ND_WHILE: {
        i386_loop_push(c, true);
        uint32_t l_cond = c->code.len;
        gen_cond_eax(c, n->cond);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_end = i386_jcc_rel32(&c->code, CC_E);
        gen_stmt(c, n->then_br);
        uint32_t j_back = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_back, l_cond);
        i386_patch_rel32(&c->code, j_end, c->code.len);
        i386_loop_pop(c, c->code.len, l_cond);
        return;
    }
    case ND_DO: {
        i386_loop_push(c, true);
        uint32_t l_body = c->code.len;
        gen_stmt(c, n->then_br);
        uint32_t l_cond = c->code.len;
        gen_cond_eax(c, n->cond);
        b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
        uint32_t j_back = i386_jcc_rel32(&c->code, CC_NE);
        i386_patch_rel32(&c->code, j_back, l_body);
        i386_loop_pop(c, c->code.len, l_cond);
        return;
    }
    case ND_FOR: {
        i386_loop_push(c, true);
        if (n->init) gen_stmt(c, n->init);
        uint32_t l_cond = c->code.len;
        uint32_t j_end = 0;
        if (n->cond) {
            gen_cond_eax(c, n->cond);
            b_u8(&c->code, 0x85); b_u8(&c->code, 0xC0);
            j_end = i386_jcc_rel32(&c->code, CC_E);
        }
        gen_stmt(c, n->then_br);
        uint32_t l_inc = c->code.len;
        if (n->inc) {
            gen_expr(c, n->inc);
            if (i386_is_hw_fp(c, n->inc->ty)) i386_fp_pop_discard(c);
        }
        uint32_t j_back = i386_jmp_rel32(&c->code);
        i386_patch_rel32(&c->code, j_back, l_cond);
        if (n->cond) i386_patch_rel32(&c->code, j_end, c->code.len);
        i386_loop_pop(c, c->code.len, l_inc);
        return;
    }
    case ND_SWITCH: {
        gen_expr(c, n->cond);
        i386_loop_push(c, false);
        int sw_base = c->nswp;
        for (const sgcc_node_t *cs = n->case_next; cs; cs = cs->case_next) {
            i386_cmp_r_imm(&c->code, R32_EAX, (int32_t)cs->ival);
            uint32_t je = i386_jcc_rel32(&c->code, CC_E);
            if (c->nswp >= c->cap_swp) {
                c->cap_swp = c->cap_swp ? c->cap_swp * 2 : 32;
                c->swp = (i386_sw_t *)realloc(c->swp, (size_t)c->cap_swp * sizeof(i386_sw_t));
            }
            c->swp[c->nswp].node = cs;
            c->swp[c->nswp].j_off = je;
            c->nswp++;
        }
        uint32_t j_def = i386_jmp_rel32(&c->code);
        if (n->default_case) {
            if (c->nswp >= c->cap_swp) {
                c->cap_swp = c->cap_swp ? c->cap_swp * 2 : 32;
                c->swp = (i386_sw_t *)realloc(c->swp, (size_t)c->cap_swp * sizeof(i386_sw_t));
            }
            c->swp[c->nswp].node = n->default_case;
            c->swp[c->nswp].j_off = j_def;
            c->nswp++;
        } else {
            i386_loop_add_break(c, j_def);
        }
        gen_stmt(c, n->then_br);
        c->nswp = sw_base;
        i386_loop_pop(c, c->code.len, 0);
        return;
    }
    case ND_CASE:
    case ND_DEFAULT:
        for (int i = 0; i < c->nswp; i++) {
            if (c->swp[i].node == n) {
                i386_patch_rel32(&c->code, c->swp[i].j_off, c->code.len);
                break;
            }
        }
        gen_stmt(c, n->lhs);
        return;
    case ND_LABEL:
        if (n->label_name) i386_define_lbl(c, n->label_name);
        gen_stmt(c, n->lhs);
        return;
    case ND_GOTO:
        if (n->label_name) i386_emit_goto_lbl(c, n->label_name);
        return;
    case ND_BREAK: {
        uint32_t j = i386_jmp_rel32(&c->code);
        i386_loop_add_break(c, j);
        return;
    }
    case ND_CONTINUE: {
        uint32_t j = i386_jmp_rel32(&c->code);
        i386_loop_add_cont(c, j);
        return;
    }
    case ND_RETURN: {
        if (n->lhs) {
            const sgcc_type_t *rty = (c->cur_fn && c->cur_fn->ty) ? c->cur_fn->ty->ret_ty : NULL;
            const sgcc_node_t *const v = n->lhs;
            sgcc_node_t cast = {0};
            // char・short・_Bool を返すときは、型の幅にそろえた値を EAX に入れる（呼んだ側はそのまま使う）
            const bool narrow = rty && rty->size > 0 && rty->size < 4 && !i386_is_mem_ty(c, rty) && v->ty && !i386_is_mem_ty(c, v->ty) &&
                                !((v->kind == ND_CAST || v->kind == ND_VAR || v->kind == ND_DEREF || v->kind == ND_MEMBER || v->kind == ND_CALL) &&
                                  v->ty->kind == rty->kind && v->ty->size == rty->size && v->ty->is_unsigned == rty->is_unsigned);
            if (narrow) {
                cast.kind = ND_CAST;
                cast.ty = (sgcc_type_t *)rty;
                cast.lhs = n->lhs;
                cast.line = n->line;
            }
            gen_expr(c, narrow ? &cast : n->lhs);
            if (narrow) {
                // 変換済み
            } else if (i386_is_hw_fp(c, rty) && !i386_is_hw_fp(c, n->lhs->ty)) {
                i386_int_to_fp(c, n->lhs->ty && n->lhs->ty->is_unsigned);
            } else if (!i386_is_hw_fp(c, rty) && i386_is_hw_fp(c, n->lhs->ty)) {
                i386_fp_to_int(c, rty && rty->is_unsigned);
            }
            if (i386_is_hw_fp(c, rty) && c->fp_depth > 0) c->fp_depth--;
        }
        uint32_t jr = i386_jmp_rel32(&c->code);
        if (c->nret >= c->cap_ret) {
            c->cap_ret = c->cap_ret ? c->cap_ret * 2 : 8;
            c->ret_patches = (uint32_t *)realloc(c->ret_patches, (size_t)c->cap_ret * sizeof(uint32_t));
        }
        c->ret_patches[c->nret++] = jr;
        return;
    }
    case ND_ASM:
        gen_inline_asm(c, n->asm_text);
        return;
    default:
        gen_expr(c, n);
        if (i386_is_hw_fp(c, n->ty)) i386_fp_pop_discard(c);
        return;
    }
}

// ---- Function codegen ----
static void i386_assign_offsets(i386_ctx_t *c, sgcc_obj_t *fn) {
    // Parameters: fn->params is reverse declaration order (tail = arg 0 at [EBP+8])
    sgcc_obj_t *plist[64];
    int np = 0;
    for (sgcc_obj_t *p = fn->params; p && np < 64; p = p->next) plist[np++] = p;
    int poff = 8;
    for (int i = np - 1; i >= 0; i--) {
        plist[i]->offset = poff;
        int sz = plist[i]->ty ? plist[i]->ty->size : 4;
        int slot = i386_is_hw_fp(c, plist[i]->ty)
                   ? (plist[i]->ty->kind == TY_FLOAT ? 4 : 8)
                   : ((sz + 3) & ~3);
        if (slot < 4) slot = 4;
        poff += slot;
    }
    c->cur_va_off = poff;
    c->cur_param_bytes = poff - 8;

    // Locals (skip params, which are the tail of fn->locals)
    int loff = 0;
    for (sgcc_obj_t *l = fn->locals; l; l = l->next) {
        bool is_p = false;
        for (int i = 0; i < np; i++) {
            if (plist[i] == l) { is_p = true; break; }
        }
        if (is_p) continue;
        int sz = (l->ty && l->ty->size > 0) ? l->ty->size : 4;
        int al = (l->ty && l->ty->align > 0) ? l->ty->align : 4;
        if (al < 4) al = 4;
        if (al > 8) al = 8;
        loff = (loff + sz + al - 1) & ~(al - 1);
        l->offset = -loff;
    }
    fn->stack_size = (loff + 15) & ~15;
}

static void gen_func(i386_ctx_t *c, sgcc_obj_t *fn) {
    c->cur_fn = fn;
    c->fp_depth = 0;
    c->nret = 0;
    c->nloop = 0;
    c->nswp = 0;
    for (int i = 0; i < c->nlbl; i++) {
        free(c->lbls[i].name);
        free(c->lbls[i].patches);
    }
    c->nlbl = 0;

    i386_assign_offsets(c, fn);
    c->cur_is_stdcall = (fn->ty && fn->ty->is_stdcall) ||
                        ((fn->win16_flags & SGCC_W32_STDCALL) != 0);

    // Align function entry (16-byte L1 cache line on 80486, 4-byte on 80386)
    uint32_t fn_align_mask = c->is_486 ? 15u : 3u;
    while (c->code.len & fn_align_mask) b_u8(&c->code, 0x90);
    i386_def_sym(c, fn->name, I386_SEC_TEXT, c->code.len, !fn->is_static);
    if (fn->win16_flags & SGCC_W16_EXPORT) {
        i386_add_export(c, fn->name);
    }

    // Prologue
    i386_push_r(&c->code, R32_EBP);
    i386_mov_rr(&c->code, R32_EBP, R32_ESP);
    if (fn->stack_size > 0) {
        i386_sub_r_imm(&c->code, R32_ESP, fn->stack_size);
    }

    gen_stmt(c, fn->body);

    // Epilogue
    uint32_t epi = c->code.len;
    for (int i = 0; i < c->nret; i++) {
        i386_patch_rel32(&c->code, c->ret_patches[i], epi);
    }
    i386_mov_rr(&c->code, R32_ESP, R32_EBP);
    i386_pop_r(&c->code, R32_EBP);
    if (c->cur_is_stdcall && c->cur_param_bytes > 0) {
        b_u8(&c->code, 0xC2);
        b_u16(&c->code, (uint16_t)c->cur_param_bytes);
    } else {
        b_u8(&c->code, 0xC3);
    }
    sgcc_fn_emitted(c->unit, fn);
    c->cur_fn = NULL;
}

// ---- Global data layout ----
static void i386_emit_globals(i386_ctx_t *c) {
    for (sgcc_obj_t *g = c->unit->globals; g; g = g->next) {
        if (g->is_func || g->is_extern) continue;
        int sz = g->init_len > 0 ? g->init_len : (g->ty && g->ty->size > 0 ? g->ty->size : 4);
        int al = (g->ty && g->ty->align > 0) ? g->ty->align : 4;
        if (al > 8) al = 8;
        bool is_str = (g->name && strncmp(g->name, ".Lstr", 5) == 0);
        if (is_str) {
            uint32_t off = c->rodata.len;
            i386_def_sym(c, g->name, I386_SEC_RODATA, off, false);
            if (g->init_data && g->init_len > 0) b_bytes(&c->rodata, g->init_data, (uint32_t)g->init_len);
            else for (int k = 0; k < sz; k++) b_u8(&c->rodata, 0);
            for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
                i386_add_grel(c, I386_SEC_RODATA, off + (uint32_t)r->offset, r->sym_name, (int32_t)r->addend);
            }
        } else if (g->has_init || g->init_data || g->init_relocs) {
            while (c->data.len & (uint32_t)(al - 1)) b_u8(&c->data, 0);
            uint32_t off = c->data.len;
            i386_def_sym(c, g->name, I386_SEC_DATA, off, !g->is_static);
            if (g->init_data && g->init_len > 0) {
                b_bytes(&c->data, g->init_data, (uint32_t)g->init_len);
                for (int k = g->init_len; k < sz; k++) b_u8(&c->data, 0);
            } else {
                for (int k = 0; k < sz; k++) b_u8(&c->data, 0);
            }
            for (const sgcc_greloc_t *r = g->init_relocs; r; r = r->next) {
                i386_add_grel(c, I386_SEC_DATA, off + (uint32_t)r->offset, r->sym_name, (int32_t)r->addend);
            }
        } else {
            c->bss_len = (c->bss_len + (uint32_t)(al - 1)) & ~(uint32_t)(al - 1);
            i386_def_sym(c, g->name, I386_SEC_BSS, c->bss_len, !g->is_static);
            c->bss_len += (uint32_t)sz;
        }
    }
}

// Emit PE32 JMP [IAT] thunks for any imported functions whose address was taken
static void i386_emit_pe_thunks(i386_ctx_t *c) {
    if (c->fmt != I386_FMT_PE32) return;
    for (const sgcc_obj_t *g = c->unit->globals; g; g = g->next) {
        if (!g->is_func || !(g->win16_flags & SGCC_W32_IMPORT) || !g->import_mod || !g->import_sym) continue;
        char thk[160], key[160];
        snprintf(thk, sizeof thk, "__thk_%s", g->name);
        if (!i386_sym_needed(c, thk)) continue;
        snprintf(key, sizeof key, "__imp_%s", g->import_sym);
        i386_ensure_import(c, key, g->import_mod, g->import_sym);
        i386_def_sym(c, thk, I386_SEC_TEXT, c->code.len, false);
        b_u8(&c->code, 0xFF); b_u8(&c->code, 0x25); // JMP DWORD PTR [disp32]
        i386_add_fixup(c, c->code.len, key, I386_FX_IAT32, 0);
        b_u32(&c->code, 0);
    }
}

// ---- Core compile driver ----
static bool i386_compile_unit(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                              i386_fmt_t fmt, bool obj_mode,
                              i386_ctx_t *c, bool *out_is_dll, bool *out_is_gui,
                              sgcc_diag_t *diag) {
    memset(c, 0, sizeof(*c));
    c->unit = unit;
    c->diag = diag;
    c->fmt = fmt;
    c->cpu_level = sgcc_i386_cpu_level(unit->target, opts);
    c->k6_sub = i386_k6_sub(unit->target, opts);
    c->is_486 = (c->cpu_level >= 4);
    c->has_mmx = sgcc_i386_has_mmx(unit->target, opts);
    c->has_sse = sgcc_i386_has_sse(unit->target, opts);
    c->has_3dnow = sgcc_i386_has_3dnow(unit->target, opts);
    c->has_3dnow_ext = sgcc_i386_has_3dnow_ext(unit->target, opts);
    c->p4_sub = i386_p4_sub(unit->target, opts);
    c->has_mmxext = c->has_sse || i386_k7_sub(unit->target, opts) != 0;
    c->has_ct386 = sgcc_i386_has_ct386(unit->target, opts);
    c->has_ibm_msr = sgcc_i386_has_ibm_msr(unit->target, opts);
    c->has_cyrix_emmi = sgcc_i386_has_cyrix_emmi(unit->target, opts);
    c->padlock_level = sgcc_i386_padlock_level(unit->target, opts);
    c->has_zhaoxin_gmi = sgcc_i386_has_zhaoxin_gmi(unit->target, opts);
    c->elf_cpu_code = i386_elf_cpu_code(unit->target, opts, c->cpu_level, c->k6_sub, c->has_mmx, c->has_sse);
    c->has_fpu = sgcc_i386_has_fpu(unit->target, opts);
    c->obj_mode = obj_mode;

    bool has_main = false, has_winmain = false, has_dllmain = false, has_exports = false;
    bool winmain_std = false, dllmain_std = false;
    for (const sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (!g->is_func || !g->is_defined) continue;
        if (strcmp(g->name, "main") == 0) has_main = true;
        if (strcmp(g->name, "WinMain") == 0) {
            has_winmain = true;
            winmain_std = (g->ty && g->ty->is_stdcall) || ((g->win16_flags & SGCC_W32_STDCALL) != 0);
        }
        if (strcmp(g->name, "DllMain") == 0) {
            has_dllmain = true;
            dllmain_std = (g->ty && g->ty->is_stdcall) || ((g->win16_flags & SGCC_W32_STDCALL) != 0);
        }
        if (g->win16_flags & SGCC_W16_EXPORT) has_exports = true;
    }
    bool is_dll = (fmt == I386_FMT_PE32) && (has_dllmain || (!has_main && !has_winmain && has_exports));
    bool is_gui = (fmt == I386_FMT_PE32) && !is_dll && has_winmain && !has_main;
    if (out_is_dll) *out_is_dll = is_dll;
    if (out_is_gui) *out_is_gui = is_gui;

    if (!obj_mode) {
        i386_emit_startup(c, has_main, has_winmain, has_dllmain, is_dll, winmain_std, dllmain_std);
    }

    i386_emit_globals(c);

    for (sgcc_obj_t *g = unit->globals; g; g = g->next) {
        if (g->is_func && g->is_defined) {
            gen_func(c, g);
            if (diag->has_error) return false;
        }
    }

    if (!obj_mode) {
        i386_emit_pe_thunks(c);
        i386_emit_needed_runtime(c);
    }
    return !diag->has_error;
}

// ---- Target entry points ----
static bool i386_emit_file_elf(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                               const char *out_path, sgcc_diag_t *diag) {
    bool is_flat = (opts && opts->fmt_name && strcmp(opts->fmt_name, "flat") == 0);
    i386_fmt_t fmt = is_flat ? I386_FMT_FLAT : I386_FMT_ELF32;
    i386_ctx_t c;
    bool ok = i386_compile_unit(unit, opts, fmt, false, &c, NULL, NULL, diag);
    if (ok) {
        ok = is_flat ? i386_write_flat(&c, out_path, diag)
                     : i386_write_elf32(&c, out_path, diag);
    }
    i386_ctx_free(&c);
    return ok;
}

static bool i386_emit_file_pe(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                              const char *out_path, sgcc_diag_t *diag) {
    i386_ctx_t c;
    bool is_dll = false, is_gui = false;
    bool ok = i386_compile_unit(unit, opts, I386_FMT_PE32, false, &c, &is_dll, &is_gui, diag);
    if (ok) {
        const char *mname = (opts && opts->app_name) ? opts->app_name : "a.exe";
        ok = i386_write_pe32(&c, out_path, is_dll, is_gui, mname, diag);
    }
    i386_ctx_free(&c);
    return ok;
}

static bool i386_emit_file_dos32(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                                 const char *out_path, sgcc_diag_t *diag) {
    i386_ctx_t c;
    bool ok = i386_compile_unit(unit, opts, I386_FMT_DOS32, false, &c, NULL, NULL, diag);
    if (ok) {
        const char *mname = (opts && opts->app_name) ? opts->app_name : "SGCC32";
        ok = i386_write_dos32_le(&c, out_path, mname, diag);
    }
    i386_ctx_free(&c);
    return ok;
}

static bool i386_build_object_elf(const sgcc_unit_t *unit, const sgcc_opts_t *opts,
                                  uint8_t **out, uint32_t *out_len, sgcc_diag_t *diag) {
    i386_ctx_t c;
    bool ok = i386_compile_unit(unit, opts, I386_FMT_ELF32, true, &c, NULL, NULL, diag);
    if (ok) {
        ok = i386_build_elf_obj(&c, unit, out, out_len, diag);
    }
    i386_ctx_free(&c);
    return ok;
}

// Runtime object builder hook for multi-file ELF32 linking (sgcc_link.c)
static bool i386_link_rt_hook(bool has_fpu, bool flat_mode,
                              const char *const *need_syms, int n_need,
                              uint8_t **out, uint32_t *out_len, sgcc_diag_t *diag) {
    i386_ctx_t c;
    memset(&c, 0, sizeof c);
    c.diag = diag;
    c.fmt = flat_mode ? I386_FMT_FLAT : I386_FMT_ELF32;
    c.has_fpu = has_fpu;
    c.obj_mode = true;

    i386_emit_startup(&c, true, false, false, false, false, false);
    // Add dummy references for every needed symbol so i386_emit_needed_runtime pulls them in
    int orig_nfix = c.nfix;
    for (int i = 0; i < n_need; i++) {
        if (need_syms[i] && *need_syms[i]) {
            i386_add_fixup(&c, 0, need_syms[i], I386_FX_REL32, 0);
        }
    }
    int dummy_end = c.nfix;
    i386_emit_needed_runtime(&c);
    // Remove dummy fixups before emitting ELF32 object
    for (int i = orig_nfix; i < dummy_end; i++) free(c.fix[i].sym);
    int tail = c.nfix - dummy_end;
    if (tail > 0) {
        memmove(&c.fix[orig_nfix], &c.fix[dummy_end], (size_t)tail * sizeof(i386_fix_t));
    }
    c.nfix = orig_nfix + tail;

    bool ok = i386_build_elf_obj(&c, NULL, out, out_len, diag);
    i386_ctx_free(&c);
    return ok;
}

// ---- Target Descriptors ----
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

sgcc_i386_rt_hook_fn sgcc_i386_get_rt_hook(void) {
    return i386_link_rt_hook;
}
