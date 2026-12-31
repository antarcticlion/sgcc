// sgcc_target.c — マルチターゲット抽象化レジストリ (MIT License)
// 2026-12-14
//   初期登録は m33-sgx のみ。将来 riscv32 / x86_64 等を追加する場合は
//   target_xxx.c を実装し、sgcc_targets_init() から sgcc_target_register() を呼ぶ。
#include "sgcc.h"
#include "sgcc_link.h"
#include <string.h>

#define SGCC_MAX_TARGETS 32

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
    sgcc_target_register(&g_sgcc_target_6502);
    sgcc_target_register(&g_sgcc_target_z80);
    sgcc_target_register(&g_sgcc_target_68000);
    sgcc_target_register(&g_sgcc_target_68000_os9);
    sgcc_target_register(&g_sgcc_target_68000_human);
    sgcc_target_register(&g_sgcc_target_68000_cpm);
    sgcc_target_register(&g_sgcc_target_cray1);
    sgcc_target_register(&g_sgcc_target_agc);
    sgcc_target_register(&g_sgcc_target_agc_64k);
    sgcc_target_register(&g_sgcc_target_s370);
    sgcc_target_register(&g_sgcc_target_hitac10);
    sgcc_h10_register_link_hooks(&g_sgcc_h10_link_hooks);
    sgcc_i386_register_rt_hook(sgcc_i386_get_rt_hook());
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
