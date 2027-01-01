/*
 * vax_disasm.c - MicroVAX II Instruction Disassembler
 */
#include "vax_disasm.h"
#include <stdio.h>
#include <string.h>

static const char *const reg_names[16] = {
    "R0","R1","R2","R3","R4","R5","R6","R7",
    "R8","R9","R10","R11","AP","FP","SP","PC"
};

/* Operand format specifiers:
 * 'b' = byte, 'w' = word, 'l' = long, 'q' = quad,
 * 'f' = F-float, 'd' = D-float, 'g' = G-float,
 * 'a' = address, '1' = branch byte disp, '2' = branch word disp
 */
typedef struct {
    const char *mnem;
    const char *ops;
} dis_ent_t;

static const dis_ent_t op_tbl[256] = {
    [0x00] = {"HALT",   ""},       [0x01] = {"NOP",    ""},
    [0x02] = {"REI",    ""},       [0x03] = {"BPT",    ""},
    [0x04] = {"RET",    ""},       [0x05] = {"RSB",    ""},
    [0x06] = {"LDPCTX", ""},       [0x07] = {"SVPCTX", ""},
    [0x08] = {"CVTPS",  "wawa"},  [0x09] = {"CVTSP",  "wawa"},
    [0x0A] = {"INDEX",  "llllll"}, [0x0B] = {"CRC",    "alwa"},
    [0x0C] = {"PROBER", "bwa"},    [0x0D] = {"PROBEW", "bwa"},
    [0x0E] = {"INSQUE", "aa"},     [0x0F] = {"REMQUE", "al"},
    [0x10] = {"BSBB",   "1"},      [0x11] = {"BRB",    "1"},
    [0x12] = {"BNEQ",   "1"},      [0x13] = {"BEQL",   "1"},
    [0x14] = {"BGTR",   "1"},      [0x15] = {"BLEQ",   "1"},
    [0x16] = {"JSB",    "a"},      [0x17] = {"JMP",    "a"},
    [0x18] = {"BGEQ",   "1"},      [0x19] = {"BLSS",   "1"},
    [0x1A] = {"BGTRU",  "1"},      [0x1B] = {"BLEQU",  "1"},
    [0x1C] = {"BVC",    "1"},      [0x1D] = {"BVS",    "1"},
    [0x1E] = {"BGEQU",  "1"},      [0x1F] = {"BLSSU",  "1"},
    [0x28] = {"MOVC3",  "waa"},    [0x29] = {"CMPC3",  "waa"},
    [0x2A] = {"SCANC",  "waab"},   [0x2B] = {"SPANC",  "waab"},
    [0x2C] = {"MOVC5",  "wabwa"},  [0x2D] = {"CMPC5",  "wabwa"},
    [0x2E] = {"MOVTC",  "wabawa"}, [0x2F] = {"MOVTUC", "wabawa"},
    [0x30] = {"BSBW",   "2"},      [0x31] = {"BRW",    "2"},
    [0x32] = {"CVTWL",  "wl"},     [0x33] = {"CVTWB",  "wb"},
    [0x39] = {"MATCHC", "wawa"},
    [0x3A] = {"LOCC",   "bwa"},    [0x3B] = {"SKPC",   "bwa"},
    [0x3C] = {"MOVZWL", "wl"},     [0x3D] = {"ACBW",   "www2"},
    [0x3E] = {"MOVAW",  "al"},     [0x3F] = {"PUSHAW", "a"},
    [0x40] = {"ADDF2",  "ff"},     [0x41] = {"ADDF3",  "fff"},
    [0x42] = {"SUBF2",  "ff"},     [0x43] = {"SUBF3",  "fff"},
    [0x44] = {"MULF2",  "ff"},     [0x45] = {"MULF3",  "fff"},
    [0x46] = {"DIVF2",  "ff"},     [0x47] = {"DIVF3",  "fff"},
    [0x48] = {"CVTFB",  "fb"},     [0x49] = {"CVTFW",  "fw"},
    [0x4A] = {"CVTFL",  "fl"},     [0x4B] = {"CVTRFL", "fl"},
    [0x4C] = {"CVTBF",  "bf"},     [0x4D] = {"CVTWF",  "wf"},
    [0x4E] = {"CVTLF",  "lf"},     [0x4F] = {"ACBF",   "fff2"},
    [0x50] = {"MOVF",   "ff"},     [0x51] = {"CMPF",   "ff"},
    [0x52] = {"MNEGF",  "ff"},     [0x53] = {"TSTF",   "f"},
    [0x54] = {"EMODF",  "fbflf"},
    [0x55] = {"POLYF",  "fwa"},    [0x56] = {"CVTFD",  "fd"},
    [0x58] = {"ADAWI",  "ww"},
    [0x5C] = {"INSQHI", "aa"},     [0x5D] = {"INSQTI", "aa"},
    [0x5E] = {"REMQHI", "al"},     [0x5F] = {"REMQTI", "al"},
    [0x60] = {"ADDD2",  "dd"},     [0x61] = {"ADDD3",  "ddd"},
    [0x62] = {"SUBD2",  "dd"},     [0x63] = {"SUBD3",  "ddd"},
    [0x64] = {"MULD2",  "dd"},     [0x65] = {"MULD3",  "ddd"},
    [0x66] = {"DIVD2",  "dd"},     [0x67] = {"DIVD3",  "ddd"},
    [0x68] = {"CVTDB",  "db"},     [0x69] = {"CVTDW",  "dw"},
    [0x6A] = {"CVTDL",  "dl"},     [0x6B] = {"CVTRDL", "dl"},
    [0x6C] = {"CVTBD",  "bd"},     [0x6D] = {"CVTWD",  "wd"},
    [0x6E] = {"CVTLD",  "ld"},     [0x6F] = {"ACBD",   "ddd2"},
    [0x70] = {"MOVD",   "dd"},     [0x71] = {"CMPD",   "dd"},
    [0x72] = {"MNEGD",  "dd"},     [0x73] = {"TSTD",   "d"},
    [0x74] = {"EMODD",  "dbdld"},
    [0x75] = {"POLYD",  "dwa"},    [0x76] = {"CVTDF",  "df"},
    [0x78] = {"ASHL",   "bll"},    [0x79] = {"ASHQ",   "bqq"},
    [0x7A] = {"EMUL",   "lllq"},   [0x7B] = {"EDIV",   "lqll"},
    [0x7C] = {"CLRQ",   "q"},      [0x7D] = {"MOVQ",   "qq"},
    [0x7E] = {"MOVAQ",  "al"},     [0x7F] = {"PUSHAQ", "a"},
    [0x80] = {"ADDB2",  "bb"},     [0x81] = {"ADDB3",  "bbb"},
    [0x82] = {"SUBB2",  "bb"},     [0x83] = {"SUBB3",  "bbb"},
    [0x84] = {"MULB2",  "bb"},     [0x85] = {"MULB3",  "bbb"},
    [0x86] = {"DIVB2",  "bb"},     [0x87] = {"DIVB3",  "bbb"},
    [0x88] = {"BISB2",  "bb"},     [0x89] = {"BISB3",  "bbb"},
    [0x8A] = {"BICB2",  "bb"},     [0x8B] = {"BICB3",  "bbb"},
    [0x8C] = {"XORB2",  "bb"},     [0x8D] = {"XORB3",  "bbb"},
    [0x8E] = {"MNEGB",  "bb"},     [0x8F] = {"CASEB",  "bbb"},
    [0x90] = {"MOVB",   "bb"},     [0x91] = {"CMPB",   "bb"},
    [0x92] = {"MCOMB",  "bb"},     [0x93] = {"BITB",   "bb"},
    [0x94] = {"CLRB",   "b"},      [0x95] = {"TSTB",   "b"},
    [0x96] = {"INCB",   "b"},      [0x97] = {"DECB",   "b"},
    [0x98] = {"CVTBL",  "bl"},     [0x99] = {"CVTBW",  "bw"},
    [0x9A] = {"MOVZBL", "bl"},     [0x9B] = {"MOVZBW", "bw"},
    [0x9C] = {"ROTL",   "bll"},    [0x9D] = {"ACBB",   "bbb2"},
    [0x9E] = {"MOVAB",  "al"},     [0x9F] = {"PUSHAB", "a"},
    [0xA0] = {"ADDW2",  "ww"},     [0xA1] = {"ADDW3",  "www"},
    [0xA2] = {"SUBW2",  "ww"},     [0xA3] = {"SUBW3",  "www"},
    [0xA4] = {"MULW2",  "ww"},     [0xA5] = {"MULW3",  "www"},
    [0xA6] = {"DIVW2",  "ww"},     [0xA7] = {"DIVW3",  "www"},
    [0xA8] = {"BISW2",  "ww"},     [0xA9] = {"BISW3",  "www"},
    [0xAA] = {"BICW2",  "ww"},     [0xAB] = {"BICW3",  "www"},
    [0xAC] = {"XORW2",  "ww"},     [0xAD] = {"XORW3",  "www"},
    [0xAE] = {"MNEGW",  "ww"},     [0xAF] = {"CASEW",  "www"},
    [0xB0] = {"MOVW",   "ww"},     [0xB1] = {"CMPW",   "ww"},
    [0xB2] = {"MCOMW",  "ww"},     [0xB3] = {"BITW",   "ww"},
    [0xB4] = {"CLRW",   "w"},      [0xB5] = {"TSTW",   "w"},
    [0xB6] = {"INCW",   "w"},      [0xB7] = {"DECW",   "w"},
    [0xB8] = {"BISPSW", "w"},      [0xB9] = {"BICPSW", "w"},
    [0xBA] = {"POPR",   "w"},      [0xBB] = {"PUSHR",  "w"},
    [0xBC] = {"CHMK",   "w"},      [0xBD] = {"CHME",   "w"},
    [0xBE] = {"CHMS",   "w"},      [0xBF] = {"CHMU",   "w"},
    [0xC0] = {"ADDL2",  "ll"},     [0xC1] = {"ADDL3",  "lll"},
    [0xC2] = {"SUBL2",  "ll"},     [0xC3] = {"SUBL3",  "lll"},
    [0xC4] = {"MULL2",  "ll"},     [0xC5] = {"MULL3",  "lll"},
    [0xC6] = {"DIVL2",  "ll"},     [0xC7] = {"DIVL3",  "lll"},
    [0xC8] = {"BISL2",  "ll"},     [0xC9] = {"BISL3",  "lll"},
    [0xCA] = {"BICL2",  "ll"},     [0xCB] = {"BICL3",  "lll"},
    [0xCC] = {"XORL2",  "ll"},     [0xCD] = {"XORL3",  "lll"},
    [0xCE] = {"MNEGL",  "ll"},     [0xCF] = {"CASEL",  "lll"},
    [0xD0] = {"MOVL",   "ll"},     [0xD1] = {"CMPL",   "ll"},
    [0xD2] = {"MCOML",  "ll"},     [0xD3] = {"BITL",   "ll"},
    [0xD4] = {"CLRL",   "l"},      [0xD5] = {"TSTL",   "l"},
    [0xD6] = {"INCL",   "l"},      [0xD7] = {"DECL",   "l"},
    [0xD8] = {"ADWC",   "ll"},     [0xD9] = {"SBWC",   "ll"},
    [0xDA] = {"MTPR",   "ll"},     [0xDB] = {"MFPR",   "ll"},
    [0xDC] = {"MOVPSL", "l"},      [0xDD] = {"PUSHL",  "l"},
    [0xDE] = {"MOVAL",  "al"},     [0xDF] = {"PUSHAL", "a"},
    [0xE0] = {"BBS",    "la1"},    [0xE1] = {"BBC",    "la1"},
    [0xE2] = {"BBSS",   "la1"},    [0xE3] = {"BBCS",   "la1"},
    [0xE4] = {"BBSC",   "la1"},    [0xE5] = {"BBCC",   "la1"},
    [0xE6] = {"BBSSI",  "la1"},    [0xE7] = {"BBCCI",  "la1"},
    [0xE8] = {"BLBS",   "l1"},     [0xE9] = {"BLBC",   "l1"},
    [0xEA] = {"FFS",    "lbal"},   [0xEB] = {"FFC",    "lbal"},
    [0xEC] = {"CMPV",   "lbal"},   [0xED] = {"CMPZV",  "lbal"},
    [0xEE] = {"EXTV",   "lbal"},   [0xEF] = {"EXTZV",  "lbal"},
    [0xF0] = {"INSV",   "llba"},   [0xF1] = {"ACBL",   "lll2"},
    [0xF2] = {"AOBLSS", "ll1"},    [0xF3] = {"AOBLEQ", "ll1"},
    [0xF4] = {"SOBGEQ", "l1"},     [0xF5] = {"SOBGTR", "l1"},
    [0xF6] = {"CVTLB",  "lb"},     [0xF7] = {"CVTLW",  "lw"},
    [0xFA] = {"CALLG",  "aa"},     [0xFB] = {"CALLS",  "la"},
    [0xFC] = {"XFC",    ""}
};

static uint8_t dis_rd8(vax_cpu_t *cpu, uint32_t addr, bool use_phys) {
    if (use_phys || !(cpu->mapen & 1u)) {
        return vax_phys_read8(cpu->bus, addr & 0x3FFFFFFFu);
    }
    uint32_t pa;
    if (!vax_mmu_translate(cpu, addr, (int)PSL_GET_CUR(cpu->psl), VAX_ACC_READ, &pa, NULL)) {
        cpu->fault.active = false;
        return 0;
    }
    return vax_phys_read8(cpu->bus, pa);
}

static uint16_t dis_rd16(vax_cpu_t *cpu, uint32_t addr, bool use_phys) {
    return (uint16_t)dis_rd8(cpu, addr, use_phys) |
           ((uint16_t)dis_rd8(cpu, addr + 1u, use_phys) << 8);
}

static uint32_t dis_rd32(vax_cpu_t *cpu, uint32_t addr, bool use_phys) {
    return (uint32_t)dis_rd8(cpu, addr, use_phys) |
           ((uint32_t)dis_rd8(cpu, addr + 1u, use_phys) << 8) |
           ((uint32_t)dis_rd8(cpu, addr + 2u, use_phys) << 16) |
           ((uint32_t)dis_rd8(cpu, addr + 3u, use_phys) << 24);
}

static int fmt_op_size(char code) {
    switch (code) {
        case 'b': return 1;
        case 'w': return 2;
        case 'l': case 'f': return 4;
        case 'q': case 'd': case 'g': return 8;
        default: return 4;
    }
}

static void fmt_spec(vax_cpu_t *cpu, uint32_t *pc, bool use_phys, char code,
                     char *buf, size_t bsz) {
    uint8_t spec = dis_rd8(cpu, (*pc)++, use_phys);
    uint8_t mode = spec >> 4;
    uint8_t reg  = spec & 0x0Fu;

    if (mode < 4u) {
        snprintf(buf, bsz, "$0x%X", spec & 0x3Fu);
        return;
    }

    char idx_str[16] = "";
    if (mode == 4u) {
        snprintf(idx_str, sizeof(idx_str), "[%s]", reg_names[reg]);
        spec = dis_rd8(cpu, (*pc)++, use_phys);
        mode = spec >> 4;
        reg  = spec & 0x0Fu;
    }

    char base[64] = "";
    int sz = fmt_op_size(code);
    switch (mode) {
        case 5u: snprintf(base, sizeof(base), "%s", reg_names[reg]); break;
        case 6u: snprintf(base, sizeof(base), "(%s)", reg_names[reg]); break;
        case 7u: snprintf(base, sizeof(base), "-(%s)", reg_names[reg]); break;
        case 8u:
            if (reg == VAX_PC) {
                if (sz == 1) {
                    uint8_t v = dis_rd8(cpu, *pc, use_phys); *pc += 1u;
                    snprintf(base, sizeof(base), "$0x%02X", v);
                } else if (sz == 2) {
                    uint16_t v = dis_rd16(cpu, *pc, use_phys); *pc += 2u;
                    snprintf(base, sizeof(base), "$0x%04X", v);
                } else if (sz == 4) {
                    uint32_t v = dis_rd32(cpu, *pc, use_phys); *pc += 4u;
                    snprintf(base, sizeof(base), "$0x%08X", v);
                } else {
                    uint32_t lo = dis_rd32(cpu, *pc, use_phys);
                    uint32_t hi = dis_rd32(cpu, *pc + 4u, use_phys);
                    *pc += 8u;
                    snprintf(base, sizeof(base), "$0x%08X%08X", hi, lo);
                }
            } else {
                snprintf(base, sizeof(base), "(%s)+", reg_names[reg]);
            }
            break;
        case 9u:
            if (reg == VAX_PC) {
                uint32_t a = dis_rd32(cpu, *pc, use_phys); *pc += 4u;
                snprintf(base, sizeof(base), "*$0x%08X", a);
            } else {
                snprintf(base, sizeof(base), "*(%s)+", reg_names[reg]);
            }
            break;
        case 10u: case 11u: {
            int8_t d = (int8_t)dis_rd8(cpu, (*pc)++, use_phys);
            const char *ind = (mode == 11u) ? "*" : "";
            if (reg == VAX_PC) snprintf(base, sizeof(base), "%s0x%08X", ind, *pc + (uint32_t)(int32_t)d);
            else snprintf(base, sizeof(base), "%s%d(%s)", ind, (int)d, reg_names[reg]);
            break;
        }
        case 12u: case 13u: {
            int16_t d = (int16_t)dis_rd16(cpu, *pc, use_phys); *pc += 2u;
            const char *ind = (mode == 13u) ? "*" : "";
            if (reg == VAX_PC) snprintf(base, sizeof(base), "%s0x%08X", ind, *pc + (uint32_t)(int32_t)d);
            else snprintf(base, sizeof(base), "%s%d(%s)", ind, (int)d, reg_names[reg]);
            break;
        }
        case 14u: case 15u: {
            uint32_t d = dis_rd32(cpu, *pc, use_phys); *pc += 4u;
            const char *ind = (mode == 15u) ? "*" : "";
            if (reg == VAX_PC) snprintf(base, sizeof(base), "%s0x%08X", ind, *pc + d);
            else snprintf(base, sizeof(base), "%s0x%X(%s)", ind, d, reg_names[reg]);
            break;
        }
        default:
            snprintf(base, sizeof(base), "?%02X", spec);
            break;
    }
    snprintf(buf, bsz, "%s%s", base, idx_str);
}

uint32_t vax_disasm_one(vax_cpu_t *cpu, uint32_t addr, bool use_phys,
                        char *out_buf, size_t out_size) {
    uint32_t pc = addr;
    uint8_t op = dis_rd8(cpu, pc++, use_phys);

    const char *mnem = NULL;
    const char *ops  = "";

    if (op == 0xFDu) {
        uint8_t op2 = dis_rd8(cpu, pc++, use_phys);
        switch (op2) {
            case 0x33: mnem = "CVTGF"; ops = "gf"; break;
            case 0x99: mnem = "CVTFG"; ops = "fg"; break;
            case 0x40: mnem = "ADDG2"; ops = "gg"; break;
            case 0x41: mnem = "ADDG3"; ops = "ggg"; break;
            case 0x42: mnem = "SUBG2"; ops = "gg"; break;
            case 0x43: mnem = "SUBG3"; ops = "ggg"; break;
            case 0x44: mnem = "MULG2"; ops = "gg"; break;
            case 0x45: mnem = "MULG3"; ops = "ggg"; break;
            case 0x46: mnem = "DIVG2"; ops = "gg"; break;
            case 0x47: mnem = "DIVG3"; ops = "ggg"; break;
            case 0x48: mnem = "CVTGB"; ops = "gb"; break;
            case 0x49: mnem = "CVTGW"; ops = "gw"; break;
            case 0x4A: mnem = "CVTGL"; ops = "gl"; break;
            case 0x4B: mnem = "CVTRGL"; ops = "gl"; break;
            case 0x4C: mnem = "CVTBG"; ops = "bg"; break;
            case 0x4D: mnem = "CVTWG"; ops = "wg"; break;
            case 0x4E: mnem = "CVTLG"; ops = "lg"; break;
            case 0x4F: mnem = "ACBG";  ops = "ggg2"; break;
            case 0x50: mnem = "MOVG";  ops = "gg"; break;
            case 0x51: mnem = "CMPG";  ops = "gg"; break;
            case 0x52: mnem = "MNEGG"; ops = "gg"; break;
            case 0x53: mnem = "TSTG";  ops = "g"; break;
            case 0x54: mnem = "EMODG"; ops = "gwglg"; break;
            case 0x55: mnem = "POLYG"; ops = "gwa"; break;
            case 0xFF: mnem = "BUGL";  ops = "l"; break;
            default:
                snprintf(out_buf, out_size, ".BYTE 0xFD, 0x%02X", op2);
                return pc - addr;
        }
    } else if (op == 0xFEu) {
        uint8_t op2 = dis_rd8(cpu, pc++, use_phys);
        if (op2 == 0xFFu) { mnem = "BUGW"; ops = "w"; }
        else {
            snprintf(out_buf, out_size, ".BYTE 0xFE, 0x%02X", op2);
            return pc - addr;
        }
    } else {
        mnem = op_tbl[op].mnem;
        ops  = op_tbl[op].ops;
    }

    if (!mnem) {
        snprintf(out_buf, out_size, ".BYTE 0x%02X", op);
        return pc - addr;
    }

    size_t pos = (size_t)snprintf(out_buf, out_size, "%-7s", mnem);
    for (int i = 0; ops[i] != '\0'; i++) {
        char obuf[80];
        if (ops[i] == '1') {
            int8_t d = (int8_t)dis_rd8(cpu, pc++, use_phys);
            snprintf(obuf, sizeof(obuf), "0x%08X", pc + (uint32_t)(int32_t)d);
        } else if (ops[i] == '2') {
            int16_t d = (int16_t)dis_rd16(cpu, pc, use_phys); pc += 2u;
            snprintf(obuf, sizeof(obuf), "0x%08X", pc + (uint32_t)(int32_t)d);
        } else {
            fmt_spec(cpu, &pc, use_phys, ops[i], obuf, sizeof(obuf));
        }
        if (pos < out_size) {
            pos += (size_t)snprintf(out_buf + pos, out_size - pos, "%s%s",
                                    (i == 0) ? " " : ", ", obuf);
        }
    }
    return pc - addr;
}
