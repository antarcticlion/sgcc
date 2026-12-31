// run_mz.c — テスト用の最小 DOS MZ .EXE / .COM ランナー（cpu8086 エミュレータ + INT 21h の一部）
// ビルド: gcc -O1 run_mz.c cpu8086.c -o run_mz   （cpu8086.{c,h} は sgnano の apps/lib/cpu）
// 使い方: run_mz file.exe|file.com  → 標準出力へ出力し、終了コードで終わる
#include "cpu8086.h"
#include "x87_emu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t ram[1024 * 1024];

static uint8_t rd(void *ctx, uint32_t a) { (void)ctx; return ram[a & 0xFFFFFu]; }
static void wr(void *ctx, uint32_t a, uint8_t v) { (void)ctx; ram[a & 0xFFFFFu] = v; }

#define STUB_SEG 0xF000u
#define LIN(seg, off) ((((uint32_t)(seg) << 4) + (uint32_t)(off)) & 0xFFFFFu)

static inline void set_sreg(cpu8086_t *c, int sr, uint16_t v) {
    c->sregs[sr] = v;
    c->seg_base[sr] = (uint32_t)v << 4;
    c->seg_limit[sr] = 0xFFFFu;
}

int main(int argc, char **argv) {
    x87_mode_t fpu_mode = X87_MODE_287;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--8087") == 0 || strcmp(argv[i], "--fpu=8087") == 0)
            fpu_mode = X87_MODE_8087;
        else if (strcmp(argv[i], "--287") == 0 || strcmp(argv[i], "--fpu=287") == 0)
            fpu_mode = X87_MODE_287;
        else if (!path)
            path = argv[i];
    }
    if (!path) { fprintf(stderr, "usage: run_mz [--8087|--287] <file.exe|file.com>\n"); return 2; }
    FILE *fp = fopen(path, "rb");
    if (!fp) { perror("fopen"); return 2; }
    static uint8_t img[1024 * 1024];
    size_t n = fread(img, 1, sizeof img, fp);
    fclose(fp);

    const uint16_t psp = 0x0800;
    cpu8086_t c;
    x87_t fpu;
    if (fpu_mode == X87_MODE_8087) cpu8086_init(&c, rd, wr, NULL);
    else cpu80286_init(&c, rd, wr, NULL);
    x87_init(&fpu, fpu_mode);
    // INT 21h ベクタ → F000:0000（IRET）
    ram[0x21 * 4 + 0] = 0; ram[0x21 * 4 + 1] = 0;
    ram[0x21 * 4 + 2] = (uint8_t)(STUB_SEG & 0xFF); ram[0x21 * 4 + 3] = (uint8_t)(STUB_SEG >> 8);
    ram[LIN(STUB_SEG, 0)] = 0xCF;
    ram[LIN(psp, 0)] = 0xCD; ram[LIN(psp, 1)] = 0x20;
    // PSP+0x02: メモリ末尾パラグラフ (640KB = 0xA000)
    ram[LIN(psp, 2)] = 0x00; ram[LIN(psp, 3)] = 0xA0;

    if (n >= 28 && img[0] == 'M' && img[1] == 'Z') {
        uint16_t cblp = img[2] | (img[3] << 8), cp = img[4] | (img[5] << 8);
        uint16_t nrel = img[6] | (img[7] << 8), hp = img[8] | (img[9] << 8);
        uint16_t ss = img[14] | (img[15] << 8), sp = img[16] | (img[17] << 8);
        uint16_t ip = img[20] | (img[21] << 8), cs = img[22] | (img[23] << 8);
        uint16_t relo = img[24] | (img[25] << 8);
        uint32_t total = cp ? (uint32_t)cp * 512u - (cblp ? 512u - cblp : 0u) : (uint32_t)n;
        uint32_t hdr = (uint32_t)hp * 16u;
        uint16_t load = (uint16_t)(psp + 0x10);
        memcpy(&ram[LIN(load, 0)], img + hdr, total - hdr);
        for (unsigned i = 0; i < nrel; i++) {
            uint16_t ro = img[relo + i * 4] | (img[relo + i * 4 + 1] << 8);
            uint16_t rs = img[relo + i * 4 + 2] | (img[relo + i * 4 + 3] << 8);
            uint32_t a = LIN((uint16_t)(load + rs), ro);
            uint16_t v = (uint16_t)(ram[a] | (ram[a + 1] << 8)) + load;
            ram[a] = (uint8_t)v; ram[a + 1] = (uint8_t)(v >> 8);
        }
        set_sreg(&c, CPU8086_CS, (uint16_t)(cs + load));
        c.ip = ip;
        set_sreg(&c, CPU8086_SS, (uint16_t)(ss + load));
        c.regs[CPU8086_SP] = sp;
    } else { // .COM
        memcpy(&ram[LIN(psp, 0x100)], img, n);
        set_sreg(&c, CPU8086_CS, psp);
        c.ip = 0x100;
        set_sreg(&c, CPU8086_SS, psp);
        c.regs[CPU8086_SP] = 0xFFFE;
    }
    set_sreg(&c, CPU8086_DS, psp);
    set_sreg(&c, CPU8086_ES, psp);

    for (unsigned long step = 0; step < 200000000UL; step++) {
        if (c.sregs[CPU8086_CS] == psp && c.ip == 0 && ram[LIN(psp, 0)] == 0xCD) {
            // INT 20h 相当（終了）
            return 0;
        }
        if (c.sregs[CPU8086_CS] == STUB_SEG && c.ip == 0) {
            uint8_t ah = (uint8_t)(c.regs[CPU8086_AX] >> 8);
            uint16_t dx = c.regs[CPU8086_DX];
            uint32_t fl = LIN(c.sregs[CPU8086_SS], c.regs[CPU8086_SP] + 4);
            switch (ah) {
            case 0x02: putchar(dx & 0xFF); break;
            case 0x4C: fflush(stdout); return c.regs[CPU8086_AX] & 0xFF;
            case 0x40: {
                uint16_t cx = c.regs[CPU8086_CX];
                for (uint16_t i = 0; i < cx; i++) putchar(ram[LIN(c.sregs[CPU8086_DS], dx + i)]);
                c.regs[CPU8086_AX] = cx;
                ram[fl] &= ~1u; // CF=0
                break;
            }
            case 0x3F: {
                uint16_t cx = c.regs[CPU8086_CX], got = 0;
                while (got < cx) {
                    int ch = getchar();
                    if (ch == EOF) break;
                    ram[LIN(c.sregs[CPU8086_DS], dx + got++)] = (uint8_t)ch;
                }
                c.regs[CPU8086_AX] = got;
                ram[fl] &= ~1u;
                break;
            }
            default: break;
            }
        }
        if (x87_try_step(&fpu, &c, ram)) {
            if (fpu.fault) {
                fprintf(stderr, "run_mz: x87 fault at %04X:%04X: %s\n",
                        (unsigned)c.sregs[CPU8086_CS], (unsigned)c.ip, fpu.fault_msg);
                return 125;
            }
            continue;
        }
        (void)cpu8086_step(&c);
        if (c.halted) break;
    }
    fprintf(stderr, "run_mz: timeout/halt\n");
    return 124;
}
