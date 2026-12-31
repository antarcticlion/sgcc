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

// =========================================================================
// NEC V20 / V30 / V25 / V35 / V33 / V53 16-bit Extension Emulator
// =========================================================================
static bool g_nec_xa_mode = false;

static uint8_t nec_get_r8(const cpu8086_t *c, int r) {
    return (r & 4) ? (uint8_t)(c->regs[r & 3] >> 8) : (uint8_t)(c->regs[r & 3] & 0xFFu);
}
static void nec_set_r8(cpu8086_t *c, int r, uint8_t v) {
    if (r & 4) c->regs[r & 3] = (uint16_t)((c->regs[r & 3] & 0x00FFu) | ((uint16_t)v << 8));
    else       c->regs[r & 3] = (uint16_t)((c->regs[r & 3] & 0xFF00u) | v);
}

static bool nec_modrm_ea16(const cpu8086_t *c, const uint8_t *m, uint32_t cs_base,
                           uint16_t *ip, uint8_t *out_modrm, bool *is_mem, uint32_t *out_lin) {
    uint8_t mr = m[(cs_base + (*ip)++) & 0xFFFFFu];
    *out_modrm = mr;
    int mod = (mr >> 6) & 3;
    int rm  = mr & 7;
    if (mod == 3) { *is_mem = false; return true; }
    *is_mem = true;
    uint16_t ea = 0;
    int sreg = CPU8086_DS;
    if (mod == 0 && rm == 6) {
        uint8_t lo = m[(cs_base + (*ip)++) & 0xFFFFFu];
        uint8_t hi = m[(cs_base + (*ip)++) & 0xFFFFFu];
        ea = (uint16_t)(lo | (hi << 8));
    } else {
        switch (rm) {
        case 0: ea = (uint16_t)(c->regs[CPU8086_BX] + c->regs[CPU8086_SI]); break;
        case 1: ea = (uint16_t)(c->regs[CPU8086_BX] + c->regs[CPU8086_DI]); break;
        case 2: ea = (uint16_t)(c->regs[CPU8086_BP] + c->regs[CPU8086_SI]); sreg = CPU8086_SS; break;
        case 3: ea = (uint16_t)(c->regs[CPU8086_BP] + c->regs[CPU8086_DI]); sreg = CPU8086_SS; break;
        case 4: ea = c->regs[CPU8086_SI]; break;
        case 5: ea = c->regs[CPU8086_DI]; break;
        case 6: ea = c->regs[CPU8086_BP]; sreg = CPU8086_SS; break;
        case 7: ea = c->regs[CPU8086_BX]; break;
        }
        if (mod == 1) {
            ea = (uint16_t)(ea + (int16_t)(int8_t)m[(cs_base + (*ip)++) & 0xFFFFFu]);
        } else if (mod == 2) {
            uint8_t lo = m[(cs_base + (*ip)++) & 0xFFFFFu];
            uint8_t hi = m[(cs_base + (*ip)++) & 0xFFFFFu];
            ea = (uint16_t)(ea + (uint16_t)(lo | (hi << 8)));
        }
    }
    *out_lin = LIN(c->sregs[sreg], ea);
    return true;
}

static bool necv_try_step(cpu8086_t *c, uint8_t *m) {
    uint32_t cs_base = (uint32_t)c->sregs[CPU8086_CS] << 4;
    uint16_t ip = c->ip;
    uint8_t op = m[(cs_base + ip) & 0xFFFFFu];
    if (op == 0x64 || op == 0x65) {
        // NEC REPNC (0x64) / REPC (0x65) + CMPSB (0xA6) / SCASB (0xAE)
        bool want_cf = (op == 0x65);
        uint8_t s = m[(cs_base + (uint16_t)(ip + 1)) & 0xFFFFFu];
        if (s == 0xA6 || s == 0xAE) {
            c->ip = (uint16_t)(ip + 2);
            int step = (c->flags & 0x0400u) ? -1 : 1;
            while (c->regs[CPU8086_CX] != 0) {
                uint8_t a = (s == 0xAE) ? (uint8_t)c->regs[CPU8086_AX]
                                        : m[LIN(c->sregs[CPU8086_DS], c->regs[CPU8086_SI])];
                uint8_t b = m[LIN(c->sregs[CPU8086_ES], c->regs[CPU8086_DI])];
                uint16_t d = (uint16_t)a - (uint16_t)b;
                c->flags = (uint16_t)((c->flags & ~0x0041u) | ((d & 0x100u) ? 1u : 0u) | (((d & 0xFFu) == 0) ? 0x40u : 0u));
                if (s == 0xA6) c->regs[CPU8086_SI] = (uint16_t)(c->regs[CPU8086_SI] + step);
                c->regs[CPU8086_DI] = (uint16_t)(c->regs[CPU8086_DI] + step);
                c->regs[CPU8086_CX]--;
                bool cf = (c->flags & 1u) != 0;
                if (cf != want_cf) break;
            }
            return true;
        }
        return false;
    }
    if (op != 0x0F) return false;
    ip++;
    uint8_t op2 = m[(cs_base + ip++) & 0xFFFFFu];

    if (op2 >= 0x10 && op2 <= 0x1F) {
        // TEST1 / CLR1 / SET1 / NOT1
        bool imm = (op2 >= 0x18);
        bool word = (op2 & 1u) != 0;
        int kind = (op2 >> 1) & 3; // 0=test1, 1=clr1, 2=set1, 3=not1
        uint8_t mr = 0; bool is_mem = false; uint32_t lin = 0;
        nec_modrm_ea16(c, m, cs_base, &ip, &mr, &is_mem, &lin);
        uint8_t b = imm ? m[(cs_base + ip++) & 0xFFFFFu] : (uint8_t)(c->regs[CPU8086_CX] & 0xFFu);
        b &= word ? 15u : 7u;
        uint16_t v = 0;
        if (is_mem) v = word ? (uint16_t)(m[lin] | (m[(lin + 1) & 0xFFFFFu] << 8)) : (uint16_t)m[lin];
        else        v = word ? c->regs[mr & 7] : (uint16_t)nec_get_r8(c, mr & 7);
        uint16_t mask = (uint16_t)(1u << b);
        if (kind == 0) {
            if (v & mask) c->flags &= (uint16_t)~0x0040u;
            else          c->flags |= 0x0040u;
        } else {
            if (kind == 1) v &= (uint16_t)~mask;
            else if (kind == 2) v |= mask;
            else v ^= mask;
            if (is_mem) {
                m[lin] = (uint8_t)(v & 0xFFu);
                if (word) m[(lin + 1) & 0xFFFFFu] = (uint8_t)(v >> 8);
            } else {
                if (word) c->regs[mr & 7] = v;
                else      nec_set_r8(c, mr & 7, (uint8_t)v);
            }
        }
        c->ip = ip;
        return true;
    }
    if (op2 == 0x28 || op2 == 0x2A) {
        // ROL4 / ROR4
        uint8_t mr = 0; bool is_mem = false; uint32_t lin = 0;
        nec_modrm_ea16(c, m, cs_base, &ip, &mr, &is_mem, &lin);
        uint8_t v = is_mem ? m[lin] : nec_get_r8(c, mr & 7);
        uint8_t al = (uint8_t)(c->regs[CPU8086_AX] & 0xFFu);
        uint8_t nv, nal;
        if (op2 == 0x28) { nv = (uint8_t)(((v & 0x0Fu) << 4) | (al & 0x0Fu)); nal = (uint8_t)((v >> 4) & 0x0Fu); }
        else             { nv = (uint8_t)(((al & 0x0Fu) << 4) | ((v >> 4) & 0x0Fu)); nal = (uint8_t)(v & 0x0Fu); }
        if (is_mem) m[lin] = nv;
        else        nec_set_r8(c, mr & 7, nv);
        nec_set_r8(c, 0, nal);
        c->ip = ip;
        return true;
    }
    if (op2 == 0x20 || op2 == 0x22 || op2 == 0x26) {
        // ADD4S / SUB4S / CMP4S
        unsigned digits = c->regs[CPU8086_CX] & 0xFFu;
        unsigned nbytes = (digits + 1u) / 2u;
        unsigned carry = 0;
        bool all_zero = true;
        for (unsigned i = 0; i < nbytes; i++) {
            uint8_t s = m[LIN(c->sregs[CPU8086_DS], (uint16_t)(c->regs[CPU8086_SI] + i))];
            uint8_t d = m[LIN(c->sregs[CPU8086_ES], (uint16_t)(c->regs[CPU8086_DI] + i))];
            uint8_t out_b = 0;
            for (int nib = 0; nib < 2; nib++) {
                int sd = (nib == 0) ? (s & 0x0F) : ((s >> 4) & 0x0F);
                int dd = (nib == 0) ? (d & 0x0F) : ((d >> 4) & 0x0F);
                int r;
                if (op2 == 0x20) {
                    r = dd + sd + (int)carry;
                    carry = (r >= 10) ? 1u : 0u;
                    if (r >= 10) r -= 10;
                } else {
                    r = dd - sd - (int)carry;
                    carry = (r < 0) ? 1u : 0u;
                    if (r < 0) r += 10;
                }
                if (r != 0) all_zero = false;
                out_b |= (uint8_t)((r & 0x0F) << (nib * 4));
            }
            if (op2 != 0x26) m[LIN(c->sregs[CPU8086_ES], (uint16_t)(c->regs[CPU8086_DI] + i))] = out_b;
        }
        c->flags = (uint16_t)((c->flags & ~0x0041u) | (carry ? 1u : 0u) | (all_zero ? 0x40u : 0u));
        c->ip = ip;
        return true;
    }
    if (op2 == 0x31 || op2 == 0x33 || op2 == 0x39 || op2 == 0x3B) {
        // INS / EXT bitfield
        bool is_ext = (op2 == 0x33 || op2 == 0x3B);
        bool imm = (op2 == 0x39 || op2 == 0x3B);
        uint8_t mr = m[(cs_base + ip++) & 0xFFFFFu];
        int r_off = mr & 7;
        int r_len = (mr >> 3) & 7;
        unsigned bit_off = nec_get_r8(c, r_off) & 15u;
        unsigned bit_len = (imm ? (m[(cs_base + ip++) & 0xFFFFFu] & 15u) : (nec_get_r8(c, r_len) & 15u)) + 1u;
        if (!is_ext) {
            uint16_t val = c->regs[CPU8086_AX];
            for (unsigned i = 0; i < bit_len; i++) {
                unsigned tb = bit_off + i;
                uint32_t addr = LIN(c->sregs[CPU8086_ES], (uint16_t)(c->regs[CPU8086_DI] + (tb >> 3)));
                uint8_t mask = (uint8_t)(1u << (tb & 7u));
                if ((val >> i) & 1u) m[addr] |= mask;
                else                 m[addr] &= (uint8_t)~mask;
            }
            unsigned end_b = bit_off + bit_len;
            c->regs[CPU8086_DI] = (uint16_t)(c->regs[CPU8086_DI] + (end_b >> 3));
            nec_set_r8(c, r_off, (uint8_t)(end_b & 7u));
        } else {
            uint16_t res = 0;
            for (unsigned i = 0; i < bit_len; i++) {
                unsigned tb = bit_off + i;
                uint32_t addr = LIN(c->sregs[CPU8086_DS], (uint16_t)(c->regs[CPU8086_SI] + (tb >> 3)));
                if ((m[addr] >> (tb & 7u)) & 1u) res |= (uint16_t)(1u << i);
            }
            c->regs[CPU8086_AX] = res;
            unsigned end_b = bit_off + bit_len;
            c->regs[CPU8086_SI] = (uint16_t)(c->regs[CPU8086_SI] + (end_b >> 3));
            nec_set_r8(c, r_off, (uint8_t)(end_b & 7u));
        }
        c->ip = ip;
        return true;
    }
    if (op2 == 0xE0 || op2 == 0xF0) {
        // V33/V53 BRKXA / RETXA (enter/exit XA mode & vector call if handler installed, else NOP)
        uint8_t vec = m[(cs_base + ip++) & 0xFFFFFu];
        g_nec_xa_mode = (op2 == 0xE0);
        uint16_t v_off = (uint16_t)(m[vec * 4] | (m[vec * 4 + 1] << 8));
        uint16_t v_seg = (uint16_t)(m[vec * 4 + 2] | (m[vec * 4 + 3] << 8));
        if (v_seg != 0 || v_off != 0) {
            c->regs[CPU8086_SP] -= 2; m[LIN(c->sregs[CPU8086_SS], c->regs[CPU8086_SP])] = (uint8_t)c->flags; m[LIN(c->sregs[CPU8086_SS], (uint16_t)(c->regs[CPU8086_SP] + 1))] = (uint8_t)(c->flags >> 8);
            c->regs[CPU8086_SP] -= 2; m[LIN(c->sregs[CPU8086_SS], c->regs[CPU8086_SP])] = (uint8_t)c->sregs[CPU8086_CS]; m[LIN(c->sregs[CPU8086_SS], (uint16_t)(c->regs[CPU8086_SP] + 1))] = (uint8_t)(c->sregs[CPU8086_CS] >> 8);
            c->regs[CPU8086_SP] -= 2; m[LIN(c->sregs[CPU8086_SS], c->regs[CPU8086_SP])] = (uint8_t)ip; m[LIN(c->sregs[CPU8086_SS], (uint16_t)(c->regs[CPU8086_SP] + 1))] = (uint8_t)(ip >> 8);
            set_sreg(c, CPU8086_CS, v_seg);
            c->ip = v_off;
        } else {
            c->ip = ip;
        }
        return true;
    }
    if (op2 == 0x25 || op2 == 0x91 || op2 == 0x92 || op2 == 0x9E) {
        // V25/V35 MOVSPA / RETRBI / FINT / STOP
        c->ip = ip;
        return true;
    }
    return false;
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
        if (necv_try_step(&c, ram)) continue;
        (void)cpu8086_step(&c);
        if (c.halted) break;
    }
    fprintf(stderr, "run_mz: timeout/halt at %04X:%04X (op=%02X %02X)\n",
            (unsigned)c.sregs[CPU8086_CS], (unsigned)c.ip,
            ram[LIN(c.sregs[CPU8086_CS], c.ip)],
            ram[LIN(c.sregs[CPU8086_CS], (uint16_t)(c.ip + 1))]);
    return 124;
}
