// sgcc_target.c — マルチターゲット抽象化レジストリ (MIT License)
// 2026-12-14
//   初期登録は m33-sgx のみ。将来 riscv32 / x86_64 等を追加する場合は
//   target_xxx.c を実装し、sgcc_targets_init() から sgcc_target_register() を呼ぶ。
#include "sgcc.h"
#include "sgcc_link.h"
#include <string.h>

#define SGCC_MAX_TARGETS 160

static const sgcc_target_t *g_targets[SGCC_MAX_TARGETS];
static int g_n_targets = 0;
static bool g_targets_inited = false;

void sgcc_target_register(const sgcc_target_t *t) {
    if (!t || g_n_targets >= SGCC_MAX_TARGETS) return;
    for (int i = 0; i < g_n_targets; i++) {
        if (strcmp(g_targets[i]->name, t->name) == 0) return;
    }
    g_targets[g_n_targets++] = t;
}

void sgcc_targets_init(void) {
    if (g_targets_inited) return;
    g_targets_inited = true;
    sgcc_target_register(&g_sgcc_target_m33);
    sgcc_target_register(&g_sgcc_target_x86);
    sgcc_target_register(&g_sgcc_target_x86_exe);
    sgcc_target_register(&g_sgcc_target_x86_ne);
    sgcc_target_register(&g_sgcc_target_i386);
    sgcc_target_register(&g_sgcc_target_i386_pe);
    sgcc_target_register(&g_sgcc_target_i386_dos32);
    sgcc_target_register(&g_sgcc_target_i486);
    sgcc_target_register(&g_sgcc_target_i486_pe);
    sgcc_target_register(&g_sgcc_target_i486_dos32);
    sgcc_target_register(&g_sgcc_target_i586);
    sgcc_target_register(&g_sgcc_target_i586_pe);
    sgcc_target_register(&g_sgcc_target_i586_dos32);
    sgcc_target_register(&g_sgcc_target_pentium_mmx);
    sgcc_target_register(&g_sgcc_target_pentium_mmx_pe);
    sgcc_target_register(&g_sgcc_target_pentium_mmx_dos32);
    sgcc_target_register(&g_sgcc_target_i686);
    sgcc_target_register(&g_sgcc_target_i686_pe);
    sgcc_target_register(&g_sgcc_target_i686_dos32);
    sgcc_target_register(&g_sgcc_target_pentium2);
    sgcc_target_register(&g_sgcc_target_pentium2_pe);
    sgcc_target_register(&g_sgcc_target_pentium2_dos32);
    sgcc_target_register(&g_sgcc_target_pentium3);
    sgcc_target_register(&g_sgcc_target_pentium3_pe);
    sgcc_target_register(&g_sgcc_target_pentium3_dos32);
    sgcc_target_register(&g_sgcc_target_k6_2);
    sgcc_target_register(&g_sgcc_target_k6_2_pe);
    sgcc_target_register(&g_sgcc_target_k6_2_dos32);
    sgcc_target_register(&g_sgcc_target_k6_2plus);
    sgcc_target_register(&g_sgcc_target_k6_2plus_pe);
    sgcc_target_register(&g_sgcc_target_k6_2plus_dos32);
    sgcc_target_register(&g_sgcc_target_k6_3);
    sgcc_target_register(&g_sgcc_target_k6_3_pe);
    sgcc_target_register(&g_sgcc_target_k6_3_dos32);
    sgcc_target_register(&g_sgcc_target_ct386);
    sgcc_target_register(&g_sgcc_target_ct386_pe);
    sgcc_target_register(&g_sgcc_target_ct386_dos32);
    sgcc_target_register(&g_sgcc_target_ibm386slc);
    sgcc_target_register(&g_sgcc_target_ibm386slc_pe);
    sgcc_target_register(&g_sgcc_target_ibm386slc_dos32);
    sgcc_target_register(&g_sgcc_target_ibm486slc2);
    sgcc_target_register(&g_sgcc_target_ibm486slc2_pe);
    sgcc_target_register(&g_sgcc_target_ibm486slc2_dos32);
    sgcc_target_register(&g_sgcc_target_cyrix_mii);
    sgcc_target_register(&g_sgcc_target_cyrix_mii_pe);
    sgcc_target_register(&g_sgcc_target_cyrix_mii_dos32);
    sgcc_target_register(&g_sgcc_target_via_c3);
    sgcc_target_register(&g_sgcc_target_via_c3_pe);
    sgcc_target_register(&g_sgcc_target_via_c3_dos32);
    sgcc_target_register(&g_sgcc_target_via_c7);
    sgcc_target_register(&g_sgcc_target_via_c7_pe);
    sgcc_target_register(&g_sgcc_target_via_c7_dos32);
    sgcc_target_register(&g_sgcc_target_via_nano);
    sgcc_target_register(&g_sgcc_target_via_nano_pe);
    sgcc_target_register(&g_sgcc_target_via_nano_dos32);
    sgcc_target_register(&g_sgcc_target_kaixian);
    sgcc_target_register(&g_sgcc_target_kaixian_pe);
    sgcc_target_register(&g_sgcc_target_kaixian_dos32);
    sgcc_target_register(&g_sgcc_target_athlon);
    sgcc_target_register(&g_sgcc_target_athlon_pe);
    sgcc_target_register(&g_sgcc_target_athlon_dos32);
    sgcc_target_register(&g_sgcc_target_athlon_xp);
    sgcc_target_register(&g_sgcc_target_athlon_xp_pe);
    sgcc_target_register(&g_sgcc_target_athlon_xp_dos32);
    sgcc_target_register(&g_sgcc_target_pentium4);
    sgcc_target_register(&g_sgcc_target_pentium4_pe);
    sgcc_target_register(&g_sgcc_target_pentium4_dos32);
    sgcc_target_register(&g_sgcc_target_prescott);
    sgcc_target_register(&g_sgcc_target_prescott_pe);
    sgcc_target_register(&g_sgcc_target_prescott_dos32);
    for (int i = 0; i < SGCC_X86_64_NTARGETS; i++) sgcc_target_register(&g_sgcc_targets_x86_64[i]);
    sgcc_target_register(&g_sgcc_target_6502);
    sgcc_target_register(&g_sgcc_target_z80);
    sgcc_target_register(&g_sgcc_target_68000);
    sgcc_target_register(&g_sgcc_target_68000_os9);
    sgcc_target_register(&g_sgcc_target_68000_human);
    sgcc_target_register(&g_sgcc_target_68000_cpm);
    sgcc_target_register(&g_sgcc_target_6809);
    sgcc_target_register(&g_sgcc_target_6809_os9);
    sgcc_target_register(&g_sgcc_target_vax);
    sgcc_target_register(&g_sgcc_target_vax_bsd);
    sgcc_target_register(&g_sgcc_target_cray1);
    sgcc_target_register(&g_sgcc_target_agc);
    sgcc_target_register(&g_sgcc_target_agc_64k);
    sgcc_target_register(&g_sgcc_target_s370);
    sgcc_target_register(&g_sgcc_target_s370_os360);
    sgcc_target_register(&g_sgcc_target_hitac10);
    sgcc_h10_register_link_hooks(&g_sgcc_h10_link_hooks);
}

void sgcc_target_use(const sgcc_target_t *t) {
    static const sgcc_target_t *used;
    if (!t || used == t) return;
    used = t;
    sgcc_mod_need(&t->emit_file);
    // 部品の中の関数なので、読み込んでから登録する
    sgcc_i386_register_rt_hook(sgcc_i386_get_rt_hook());
    sgcc_x86_64_register_rt_hook(sgcc_x86_64_get_rt_hook());
    sgcc_m6809_register_rt_hook(sgcc_m6809_get_rt_hook());
    sgcc_vax_register_rt_hook(sgcc_vax_get_rt_hook());
}

const sgcc_target_t *sgcc_target_find(const char *name) {
    sgcc_targets_init();
    if (!name || !*name) return sgcc_target_default();
    for (int i = 0; i < g_n_targets; i++) {
        if (strcmp(g_targets[i]->name, name) == 0) return g_targets[i];
    }
    if (strcmp(name, "x86-exe") == 0 || strcmp(name, "dos-exe") == 0 ||
        strcmp(name, "x86exe") == 0 || strcmp(name, "mz") == 0 ||
        strcmp(name, "exe") == 0)
        return &g_sgcc_target_x86_exe;
    if (strcmp(name, "x86-ne") == 0 || strcmp(name, "ne") == 0 ||
        strcmp(name, "win16") == 0 || strcmp(name, "x86-win16") == 0 ||
        strcmp(name, "win31") == 0 || strcmp(name, "win3") == 0)
        return &g_sgcc_target_x86_ne;
    if (strcmp(name, "i386") == 0 || strcmp(name, "386") == 0 ||
        strcmp(name, "80386") == 0 || strcmp(name, "x86-32") == 0 ||
        strcmp(name, "x86_32") == 0 || strcmp(name, "ia32") == 0 ||
        strcmp(name, "i386-elf") == 0 || strcmp(name, "i386-linux") == 0 ||
        strcmp(name, "i386-flat") == 0)
        return &g_sgcc_target_i386;
    if (strcmp(name, "i386-pe") == 0 || strcmp(name, "pe") == 0 ||
        strcmp(name, "pe32") == 0 || strcmp(name, "win32") == 0 ||
        strcmp(name, "i386-win32") == 0 || strcmp(name, "x86-pe") == 0 ||
        strcmp(name, "x86-win32") == 0)
        return &g_sgcc_target_i386_pe;
    if (strcmp(name, "i386-dos32") == 0 || strcmp(name, "dos32") == 0 ||
        strcmp(name, "dos4gw") == 0 || strcmp(name, "dos32a") == 0 ||
        strcmp(name, "i386-le") == 0 || strcmp(name, "le") == 0)
        return &g_sgcc_target_i386_dos32;
    if (strcmp(name, "i486") == 0 || strcmp(name, "486") == 0 ||
        strcmp(name, "80486") == 0 || strcmp(name, "486dx") == 0 ||
        strcmp(name, "i486-elf") == 0 || strcmp(name, "i486-linux") == 0 ||
        strcmp(name, "i486-flat") == 0)
        return &g_sgcc_target_i486;
    if (strcmp(name, "i486-pe") == 0 || strcmp(name, "486-pe") == 0 ||
        strcmp(name, "i486-win32") == 0 || strcmp(name, "486-win32") == 0)
        return &g_sgcc_target_i486_pe;
    if (strcmp(name, "i486-dos32") == 0 || strcmp(name, "486-dos32") == 0 ||
        strcmp(name, "i486-le") == 0 || strcmp(name, "486-le") == 0)
        return &g_sgcc_target_i486_dos32;
    if (strcmp(name, "i586") == 0 || strcmp(name, "586") == 0 ||
        strcmp(name, "pentium") == 0 || strcmp(name, "p5") == 0 ||
        strcmp(name, "i586-elf") == 0 || strcmp(name, "i586-linux") == 0 ||
        strcmp(name, "i586-flat") == 0 || strcmp(name, "pentium-elf") == 0)
        return &g_sgcc_target_i586;
    if (strcmp(name, "i586-pe") == 0 || strcmp(name, "586-pe") == 0 ||
        strcmp(name, "pentium-pe") == 0 || strcmp(name, "i586-win32") == 0 ||
        strcmp(name, "pentium-win32") == 0)
        return &g_sgcc_target_i586_pe;
    if (strcmp(name, "i586-dos32") == 0 || strcmp(name, "586-dos32") == 0 ||
        strcmp(name, "pentium-dos32") == 0 || strcmp(name, "i586-le") == 0 ||
        strcmp(name, "pentium-le") == 0)
        return &g_sgcc_target_i586_dos32;
    if (strcmp(name, "pentium-mmx") == 0 || strcmp(name, "i586-mmx") == 0 ||
        strcmp(name, "586-mmx") == 0 || strcmp(name, "mmx") == 0 ||
        strcmp(name, "p55c") == 0 || strcmp(name, "pentiummmx") == 0 ||
        strcmp(name, "pentium-mmx-elf") == 0 || strcmp(name, "pentium-mmx-linux") == 0)
        return &g_sgcc_target_pentium_mmx;
    if (strcmp(name, "pentium-mmx-pe") == 0 || strcmp(name, "i586-mmx-pe") == 0 ||
        strcmp(name, "586-mmx-pe") == 0 || strcmp(name, "mmx-pe") == 0 ||
        strcmp(name, "pentiummmx-pe") == 0 || strcmp(name, "pentium-mmx-win32") == 0)
        return &g_sgcc_target_pentium_mmx_pe;
    if (strcmp(name, "pentium-mmx-dos32") == 0 || strcmp(name, "i586-mmx-dos32") == 0 ||
        strcmp(name, "586-mmx-dos32") == 0 || strcmp(name, "mmx-dos32") == 0 ||
        strcmp(name, "pentiummmx-dos32") == 0 || strcmp(name, "pentium-mmx-le") == 0)
        return &g_sgcc_target_pentium_mmx_dos32;
    if (strcmp(name, "i686") == 0 || strcmp(name, "686") == 0 ||
        strcmp(name, "pentiumpro") == 0 || strcmp(name, "pentium-pro") == 0 ||
        strcmp(name, "ppro") == 0 || strcmp(name, "p6") == 0 ||
        strcmp(name, "i686-elf") == 0 || strcmp(name, "i686-linux") == 0 ||
        strcmp(name, "i686-flat") == 0)
        return &g_sgcc_target_i686;
    if (strcmp(name, "i686-pe") == 0 || strcmp(name, "686-pe") == 0 ||
        strcmp(name, "pentiumpro-pe") == 0 || strcmp(name, "ppro-pe") == 0 ||
        strcmp(name, "i686-win32") == 0)
        return &g_sgcc_target_i686_pe;
    if (strcmp(name, "i686-dos32") == 0 || strcmp(name, "686-dos32") == 0 ||
        strcmp(name, "pentiumpro-dos32") == 0 || strcmp(name, "ppro-dos32") == 0 ||
        strcmp(name, "i686-le") == 0)
        return &g_sgcc_target_i686_dos32;
    if (strcmp(name, "pentium2") == 0 || strcmp(name, "pentium-ii") == 0 ||
        strcmp(name, "pentiumii") == 0 || strcmp(name, "p2") == 0 ||
        strcmp(name, "pii") == 0 || strcmp(name, "pentium2-elf") == 0 ||
        strcmp(name, "pentium2-linux") == 0)
        return &g_sgcc_target_pentium2;
    if (strcmp(name, "pentium2-pe") == 0 || strcmp(name, "p2-pe") == 0 ||
        strcmp(name, "pentium2-win32") == 0)
        return &g_sgcc_target_pentium2_pe;
    if (strcmp(name, "pentium2-dos32") == 0 || strcmp(name, "p2-dos32") == 0 ||
        strcmp(name, "pentium2-le") == 0)
        return &g_sgcc_target_pentium2_dos32;
    if (strcmp(name, "pentium3") == 0 || strcmp(name, "pentium-iii") == 0 ||
        strcmp(name, "pentiumiii") == 0 || strcmp(name, "p3") == 0 ||
        strcmp(name, "piii") == 0 || strcmp(name, "sse") == 0 ||
        strcmp(name, "pentium3-elf") == 0 || strcmp(name, "pentium3-linux") == 0)
        return &g_sgcc_target_pentium3;
    if (strcmp(name, "pentium3-pe") == 0 || strcmp(name, "p3-pe") == 0 ||
        strcmp(name, "sse-pe") == 0 || strcmp(name, "pentium3-win32") == 0)
        return &g_sgcc_target_pentium3_pe;
    if (strcmp(name, "pentium3-dos32") == 0 || strcmp(name, "p3-dos32") == 0 ||
        strcmp(name, "sse-dos32") == 0 || strcmp(name, "pentium3-le") == 0)
        return &g_sgcc_target_pentium3_dos32;
    if (strcmp(name, "k6-2") == 0 || strcmp(name, "k62") == 0 ||
        strcmp(name, "amd-k6-2") == 0 || strcmp(name, "3dnow") == 0 ||
        strcmp(name, "k6-2-elf") == 0 || strcmp(name, "k6-2-linux") == 0)
        return &g_sgcc_target_k6_2;
    if (strcmp(name, "k6-2-pe") == 0 || strcmp(name, "k62-pe") == 0 ||
        strcmp(name, "3dnow-pe") == 0 || strcmp(name, "k6-2-win32") == 0)
        return &g_sgcc_target_k6_2_pe;
    if (strcmp(name, "k6-2-dos32") == 0 || strcmp(name, "k62-dos32") == 0 ||
        strcmp(name, "3dnow-dos32") == 0 || strcmp(name, "k6-2-le") == 0)
        return &g_sgcc_target_k6_2_dos32;
    if (strcmp(name, "k6-2+") == 0 || strcmp(name, "k62+") == 0 ||
        strcmp(name, "k6-2plus") == 0 || strcmp(name, "k62plus") == 0 ||
        strcmp(name, "amd-k6-2+") == 0 || strcmp(name, "3dnow+") == 0 ||
        strcmp(name, "k6-2+-elf") == 0 || strcmp(name, "k6-2+-linux") == 0)
        return &g_sgcc_target_k6_2plus;
    if (strcmp(name, "k6-2+-pe") == 0 || strcmp(name, "k62+-pe") == 0 ||
        strcmp(name, "k6-2plus-pe") == 0 || strcmp(name, "3dnow+-pe") == 0 ||
        strcmp(name, "k6-2+-win32") == 0)
        return &g_sgcc_target_k6_2plus_pe;
    if (strcmp(name, "k6-2+-dos32") == 0 || strcmp(name, "k62+-dos32") == 0 ||
        strcmp(name, "k6-2plus-dos32") == 0 || strcmp(name, "3dnow+-dos32") == 0 ||
        strcmp(name, "k6-2+-le") == 0)
        return &g_sgcc_target_k6_2plus_dos32;
    if (strcmp(name, "k6-3") == 0 || strcmp(name, "k63") == 0 ||
        strcmp(name, "k6-iii") == 0 || strcmp(name, "amd-k6-3") == 0 ||
        strcmp(name, "k6-3-elf") == 0 || strcmp(name, "k6-3-linux") == 0)
        return &g_sgcc_target_k6_3;
    if (strcmp(name, "k6-3-pe") == 0 || strcmp(name, "k63-pe") == 0 ||
        strcmp(name, "k6-iii-pe") == 0 || strcmp(name, "k6-3-win32") == 0)
        return &g_sgcc_target_k6_3_pe;
    if (strcmp(name, "k6-3-dos32") == 0 || strcmp(name, "k63-dos32") == 0 ||
        strcmp(name, "k6-iii-dos32") == 0 || strcmp(name, "k6-3-le") == 0)
        return &g_sgcc_target_k6_3_dos32;
    // Chips and Technologies Super386
    if (strcmp(name, "ct386") == 0 || strcmp(name, "super386") == 0 ||
        strcmp(name, "38600dx") == 0 || strcmp(name, "38605dx") == 0 ||
        strcmp(name, "ct-386") == 0 || strcmp(name, "ct38600") == 0 ||
        strcmp(name, "ct38605") == 0)
        return &g_sgcc_target_ct386;
    if (strcmp(name, "ct386-pe") == 0 || strcmp(name, "super386-pe") == 0 ||
        strcmp(name, "38605dx-pe") == 0)
        return &g_sgcc_target_ct386_pe;
    if (strcmp(name, "ct386-dos32") == 0 || strcmp(name, "super386-dos32") == 0 ||
        strcmp(name, "ct386-le") == 0)
        return &g_sgcc_target_ct386_dos32;
    // IBM 386SLC / 486SLC2 / Blue Lightning
    if (strcmp(name, "ibm386slc") == 0 || strcmp(name, "386slc") == 0 ||
        strcmp(name, "ibm-386slc") == 0)
        return &g_sgcc_target_ibm386slc;
    if (strcmp(name, "ibm386slc-pe") == 0 || strcmp(name, "386slc-pe") == 0)
        return &g_sgcc_target_ibm386slc_pe;
    if (strcmp(name, "ibm386slc-dos32") == 0 || strcmp(name, "386slc-dos32") == 0 ||
        strcmp(name, "ibm386slc-le") == 0)
        return &g_sgcc_target_ibm386slc_dos32;
    if (strcmp(name, "ibm486slc2") == 0 || strcmp(name, "486slc2") == 0 ||
        strcmp(name, "486slc") == 0 || strcmp(name, "ibm-486slc2") == 0 ||
        strcmp(name, "bluelightning") == 0 || strcmp(name, "blue-lightning") == 0 ||
        strcmp(name, "ibm-bl") == 0 || strcmp(name, "486bl") == 0)
        return &g_sgcc_target_ibm486slc2;
    if (strcmp(name, "ibm486slc2-pe") == 0 || strcmp(name, "486slc2-pe") == 0 ||
        strcmp(name, "bluelightning-pe") == 0 || strcmp(name, "486bl-pe") == 0)
        return &g_sgcc_target_ibm486slc2_pe;
    if (strcmp(name, "ibm486slc2-dos32") == 0 || strcmp(name, "486slc2-dos32") == 0 ||
        strcmp(name, "bluelightning-dos32") == 0 || strcmp(name, "ibm486slc2-le") == 0)
        return &g_sgcc_target_ibm486slc2_dos32;
    // Cyrix 6x86MX / MII (EMMI)
    if (strcmp(name, "cyrix-mii") == 0 || strcmp(name, "6x86mx") == 0 ||
        strcmp(name, "cyrix-6x86mx") == 0 || strcmp(name, "mii") == 0 ||
        strcmp(name, "m2") == 0 || strcmp(name, "cyrix-m2") == 0 ||
        strcmp(name, "emmi") == 0)
        return &g_sgcc_target_cyrix_mii;
    if (strcmp(name, "cyrix-mii-pe") == 0 || strcmp(name, "6x86mx-pe") == 0 ||
        strcmp(name, "mii-pe") == 0 || strcmp(name, "emmi-pe") == 0)
        return &g_sgcc_target_cyrix_mii_pe;
    if (strcmp(name, "cyrix-mii-dos32") == 0 || strcmp(name, "6x86mx-dos32") == 0 ||
        strcmp(name, "mii-dos32") == 0 || strcmp(name, "cyrix-mii-le") == 0)
        return &g_sgcc_target_cyrix_mii_dos32;
    // VIA C3 (Nehemiah) / C7 / Nano (PadLock)
    if (strcmp(name, "via-c3") == 0 || strcmp(name, "nehemiah") == 0 ||
        strcmp(name, "c3") == 0 || strcmp(name, "c3-2") == 0 ||
        strcmp(name, "c3-nehemiah") == 0 || strcmp(name, "via-nehemiah") == 0)
        return &g_sgcc_target_via_c3;
    if (strcmp(name, "via-c3-pe") == 0 || strcmp(name, "nehemiah-pe") == 0 ||
        strcmp(name, "c3-pe") == 0)
        return &g_sgcc_target_via_c3_pe;
    if (strcmp(name, "via-c3-dos32") == 0 || strcmp(name, "nehemiah-dos32") == 0 ||
        strcmp(name, "via-c3-le") == 0)
        return &g_sgcc_target_via_c3_dos32;
    if (strcmp(name, "via-c7") == 0 || strcmp(name, "c7") == 0 ||
        strcmp(name, "esther") == 0 || strcmp(name, "via-esther") == 0 ||
        strcmp(name, "padlock") == 0)
        return &g_sgcc_target_via_c7;
    if (strcmp(name, "via-c7-pe") == 0 || strcmp(name, "c7-pe") == 0 ||
        strcmp(name, "padlock-pe") == 0)
        return &g_sgcc_target_via_c7_pe;
    if (strcmp(name, "via-c7-dos32") == 0 || strcmp(name, "c7-dos32") == 0 ||
        strcmp(name, "via-c7-le") == 0)
        return &g_sgcc_target_via_c7_dos32;
    if (strcmp(name, "via-nano") == 0 || strcmp(name, "nano") == 0 ||
        strcmp(name, "isaiah") == 0 || strcmp(name, "via-isaiah") == 0)
        return &g_sgcc_target_via_nano;
    if (strcmp(name, "via-nano-pe") == 0 || strcmp(name, "nano-pe") == 0)
        return &g_sgcc_target_via_nano_pe;
    if (strcmp(name, "via-nano-dos32") == 0 || strcmp(name, "nano-dos32") == 0 ||
        strcmp(name, "via-nano-le") == 0)
        return &g_sgcc_target_via_nano_dos32;
    // Zhaoxin KaiXian (KX-5000 / KX-6000 / KX-7000 GMI SM3/SM4/SM2)
    {   // x86-64 の別名（末尾の -pe で PE32+）
        const size_t bl = sgcc_x86_64_base_len(name);
        const char *const base = sgcc_x86_64_alias(name, bl);
        for (int i = 0; (base != NULL) && (i < SGCC_X86_64_NTARGETS); i++) {
            const sgcc_target_t *const t = &g_sgcc_targets_x86_64[i];
            if ((sgcc_x86_64_base_len(t->name) == strlen(base)) && (strncmp(t->name, base, strlen(base)) == 0) &&
                (sgcc_target_is_x86_64_pe(t) == (name[bl] != '\0'))) return t;
        }
    }
    {   // Pentium 4 世代の別名（末尾の -pe・-dos32 で形式を選ぶ）
        static const sgcc_target_t *const p4[2][3] = {
            {&g_sgcc_target_pentium4, &g_sgcc_target_pentium4_pe, &g_sgcc_target_pentium4_dos32},
            {&g_sgcc_target_prescott, &g_sgcc_target_prescott_pe, &g_sgcc_target_prescott_dos32}};
        char base[32];
        size_t n = strlen(name);
        int fmt = 0;
        if (n > 3u && strcmp(name + n - 3u, "-pe") == 0) { fmt = 1; n -= 3u; }
        else if (n > 6u && strcmp(name + n - 6u, "-dos32") == 0) { fmt = 2; n -= 6u; }
        if (n < sizeof base) {
            memcpy(base, name, n);
            base[n] = '\0';
            const int sub = sgcc_p4_sub_from_name(base);
            if (sub > 0) return p4[sub - 1][fmt];
        }
    }
    if (strcmp(name, "athlon") == 0 ||
        strcmp(name, "k7") == 0 ||
        strcmp(name, "athlon-tbird") == 0 ||
        strcmp(name, "thunderbird") == 0 ||
        strcmp(name, "duron") == 0)
        return &g_sgcc_target_athlon;
    if (strcmp(name, "athlon-pe") == 0 ||
        strcmp(name, "k7-pe") == 0 ||
        strcmp(name, "athlon-tbird-pe") == 0 ||
        strcmp(name, "thunderbird-pe") == 0 ||
        strcmp(name, "duron-pe") == 0)
        return &g_sgcc_target_athlon_pe;
    if (strcmp(name, "athlon-dos32") == 0 ||
        strcmp(name, "k7-dos32") == 0 ||
        strcmp(name, "athlon-tbird-dos32") == 0 ||
        strcmp(name, "thunderbird-dos32") == 0 ||
        strcmp(name, "duron-dos32") == 0)
        return &g_sgcc_target_athlon_dos32;
    if (strcmp(name, "athlon-xp") == 0 ||
        strcmp(name, "athlonxp") == 0 ||
        strcmp(name, "athlon-mp") == 0 ||
        strcmp(name, "athlon-4") == 0)
        return &g_sgcc_target_athlon_xp;
    if (strcmp(name, "athlon-xp-pe") == 0 ||
        strcmp(name, "athlonxp-pe") == 0 ||
        strcmp(name, "athlon-mp-pe") == 0 ||
        strcmp(name, "athlon-4-pe") == 0)
        return &g_sgcc_target_athlon_xp_pe;
    if (strcmp(name, "athlon-xp-dos32") == 0 ||
        strcmp(name, "athlonxp-dos32") == 0 ||
        strcmp(name, "athlon-mp-dos32") == 0 ||
        strcmp(name, "athlon-4-dos32") == 0)
        return &g_sgcc_target_athlon_xp_dos32;
    if (strcmp(name, "kaixian") == 0 || strcmp(name, "zhaoxin") == 0 ||
        strcmp(name, "kx5000") == 0 || strcmp(name, "kx6000") == 0 ||
        strcmp(name, "kx7000") == 0 || strcmp(name, "kx-5000") == 0 ||
        strcmp(name, "kx-6000") == 0 || strcmp(name, "kx-7000") == 0 ||
        strcmp(name, "lujiazui") == 0 || strcmp(name, "zhangjiang") == 0 ||
        strcmp(name, "yongfeng") == 0 || strcmp(name, "gmi") == 0)
        return &g_sgcc_target_kaixian;
    if (strcmp(name, "kaixian-pe") == 0 || strcmp(name, "zhaoxin-pe") == 0 ||
        strcmp(name, "kx6000-pe") == 0 || strcmp(name, "gmi-pe") == 0)
        return &g_sgcc_target_kaixian_pe;
    if (strcmp(name, "kaixian-dos32") == 0 || strcmp(name, "zhaoxin-dos32") == 0 ||
        strcmp(name, "kx6000-dos32") == 0 || strcmp(name, "kaixian-le") == 0)
        return &g_sgcc_target_kaixian_dos32;
    if (strcmp(name, "cpm65") == 0 || strcmp(name, "cpm65-6502") == 0 ||
        strcmp(name, "6502-cpm65") == 0)
        return &g_sgcc_target_6502;
    if (strcmp(name, "cpm80") == 0 || strcmp(name, "cpm-z80") == 0 ||
        strcmp(name, "cpm80-z80") == 0)
        return &g_sgcc_target_z80;
    if (strcmp(name, "m68k") == 0 || strcmp(name, "mc68000") == 0 ||
        strcmp(name, "68k") == 0 || strcmp(name, "m68000") == 0)
        return &g_sgcc_target_68000;
    if (strcmp(name, "os9") == 0 || strcmp(name, "os9-68000") == 0 ||
        strcmp(name, "68000-os9k") == 0 || strcmp(name, "m68k-os9") == 0)
        return &g_sgcc_target_68000_os9;
    if (strcmp(name, "human68k") == 0 || strcmp(name, "human68k-68000") == 0 ||
        strcmp(name, "68000-human68k") == 0 || strcmp(name, "x68000") == 0 ||
        strcmp(name, "68000-x") == 0)
        return &g_sgcc_target_68000_human;
    if (strcmp(name, "cpm68k") == 0 || strcmp(name, "cpm-68k") == 0 ||
        strcmp(name, "68000-cpm68k") == 0 || strcmp(name, "68000-cpm-68k") == 0)
        return &g_sgcc_target_68000_cpm;
    if (strcmp(name, "mc6809") == 0 || strcmp(name, "m6809") == 0 || strcmp(name, "6809e") == 0 ||
        strcmp(name, "6309") == 0 || strcmp(name, "6809-flat") == 0)
        return &g_sgcc_target_6809;
    if (strcmp(name, "os9-6809") == 0 || strcmp(name, "m6809-os9") == 0 || strcmp(name, "mc6809-os9") == 0 ||
        strcmp(name, "6309-os9") == 0 || strcmp(name, "coco-os9") == 0)
        return &g_sgcc_target_6809_os9;
    if (strcmp(name, "vax-flat") == 0 || strcmp(name, "microvax") == 0 || strcmp(name, "uvax2") == 0 ||
        strcmp(name, "microvax2") == 0 || strcmp(name, "vax-11") == 0)
        return &g_sgcc_target_vax;
    if (strcmp(name, "vax-43bsd") == 0 || strcmp(name, "vax-4.3bsd") == 0 || strcmp(name, "vax-aout") == 0 ||
        strcmp(name, "43bsd") == 0)
        return &g_sgcc_target_vax_bsd;
    if (strcmp(name, "cray1") == 0 || strcmp(name, "cray-1") == 0 ||
        strcmp(name, "cray") == 0 || strcmp(name, "cry") == 0)
        return &g_sgcc_target_cray1;
    if (strcmp(name, "agc") == 0 || strcmp(name, "apollo") == 0 ||
        strcmp(name, "block2") == 0 || strcmp(name, "agc-block2") == 0)
        return &g_sgcc_target_agc;
    if (strcmp(name, "agc64k") == 0 || strcmp(name, "block2-64k") == 0)
        return &g_sgcc_target_agc_64k;
    if (strcmp(name, "s370") == 0 || strcmp(name, "s360") == 0 ||
        strcmp(name, "370") == 0 || strcmp(name, "360") == 0 ||
        strcmp(name, "m168") == 0 || strcmp(name, "s370m168") == 0)
        return &g_sgcc_target_s370;
    if (strcmp(name, "os360") == 0 || strcmp(name, "s360-os360") == 0) return &g_sgcc_target_s370_os360;
    if (strcmp(name, "h10") == 0 || strcmp(name, "hitac-10") == 0 ||
        strcmp(name, "hitac10-ext") == 0)
        return &g_sgcc_target_hitac10;
    return NULL;
}

const sgcc_target_t *sgcc_target_default(void) {
    sgcc_targets_init();
    return g_n_targets > 0 ? g_targets[0] : NULL;
}

int sgcc_target_count(void) {
    sgcc_targets_init();
    return g_n_targets;
}

const sgcc_target_t *sgcc_target_get(int idx) {
    sgcc_targets_init();
    if (idx < 0 || idx >= g_n_targets) return NULL;
    return g_targets[idx];
}
