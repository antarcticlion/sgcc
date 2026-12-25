// AGC（Apollo Guidance Computer）の像をホストで走らせる小さな実行役（試験用）
//   agc_run [--max=命令数] file.agc
// テレメトリ（チャンネル 034）の下 7 ビットを標準出力へ文字として出し、チャンネル
// 077 へ書かれた値を終了コードにする。エミュレータのコア（agc_cpu.c）は sgnano の
// comrun と同じもの。
#include "agc_defs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t io_read(agc_cpu_t *cpu, uint16_t ch, void *user) {
    (void)user;
    return cpu->channels[ch];
}

static void io_write(agc_cpu_t *cpu, uint16_t ch, uint16_t val, void *user) {
    (void)cpu;
    (void)user;
    if (ch == AGC_CH_TELEM1 && (val & 0177u) != 0u) putchar((int)(val & 0177u));
}

int main(int argc, char **argv) {
    unsigned long long max = 400000000ull;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strncmp(argv[i], "--max=", 6) == 0) max = strtoull(argv[i] + 6, NULL, 10);
        else path = argv[i];
    }
    FILE *fp = path ? fopen(path, "rb") : NULL;
    if (!fp) {
        fprintf(stderr, "agc_run: cannot open the image\n");
        return 200;
    }
    static uint8_t image[1u << 20];
    size_t n = fread(image, 1, sizeof image, fp);
    fclose(fp);

    agc_cpu_t *cpu = (agc_cpu_t *)malloc(sizeof *cpu);
    if (!cpu) return 200;
    agc_cpu_init(cpu);
    if (agc_load_binary(cpu, image, n, AGC_BIN_AUTO, 0) < 0) {
        fprintf(stderr, "agc_run: not an AGC image\n");
        free(cpu);
        return 200;
    }
    agc_cpu_set_io(cpu, io_read, io_write, NULL);
    while (!cpu->halted && cpu->instr_count < max) agc_cpu_step(cpu);
    int rc = cpu->halted ? (cpu->exit_code & 0377) : 201;
    if (!cpu->halted) fprintf(stderr, "agc_run: stopped after %llu instructions\n", max);
    free(cpu);
    return rc;
}
