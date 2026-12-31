// x87_emu.h — 8087 / 80287 math coprocessor emulator for sgcc run_mz & run_ne test runners
// MIT License
#ifndef SGCC_X87_EMU_H
#define SGCC_X87_EMU_H

#include "cpu8086.h"
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef enum {
    X87_MODE_287 = 0,  // 80287 (allows FNSTSW AX, rejects 387-only opcodes)
    X87_MODE_8087 = 1  // strict 8087 (rejects FNSTSW AX and 387-only opcodes)
} x87_mode_t;

typedef struct {
    x87_mode_t mode;
    double regs[8];
    bool valid[8];
    uint8_t top;
    uint16_t sw;
    uint16_t cw;
    uint64_t insn_count;
    bool fault;
    char fault_msg[128];
} x87_t;

static void x87_reset(x87_t *f) {
    memset(f->regs, 0, sizeof f->regs);
    memset(f->valid, 0, sizeof f->valid);
    f->top = 0;
    f->sw = 0;
    f->cw = 0x037Fu;
}

static void x87_init(x87_t *f, x87_mode_t mode) {
    memset(f, 0, sizeof *f);
    f->mode = mode;
    x87_reset(f);
}

static inline uint8_t x87_idx(const x87_t *f, unsigned i) {
    return (uint8_t)((f->top + i) & 7u);
}

static inline void x87_push(x87_t *f, double v) {
    f->top = (uint8_t)((f->top - 1u) & 7u);
    if (f->valid[f->top]) {
        f->sw |= 0x0041u; // IE | SF
        f->fault = true;
        snprintf(f->fault_msg, sizeof f->fault_msg, "x87 stack overflow");
        f->regs[f->top] = NAN;
        return;
    }
    f->regs[f->top] = v;
    f->valid[f->top] = true;
}

static inline double x87_pop(x87_t *f) {
    if (!f->valid[f->top]) {
        f->sw |= 0x0041u;
        f->fault = true;
        snprintf(f->fault_msg, sizeof f->fault_msg, "x87 stack underflow");
        return NAN;
    }
    double v = f->regs[f->top];
    f->valid[f->top] = false;
    f->top = (uint8_t)((f->top + 1u) & 7u);
    return v;
}

static inline double x87_round_cw(const x87_t *f, double v) {
    if (isnan(v) || isinf(v)) return v;
    unsigned rc = (f->cw >> 10) & 3u;
    switch (rc) {
    case 0: return rint(v);  // nearest even
    case 1: return floor(v); // -inf
    case 2: return ceil(v);  // +inf
    default: return trunc(v); // toward zero
    }
}

static inline void x87_set_cc(x87_t *f, double a, double b) {
    f->sw &= (uint16_t)~0x4500u; // clear C3 (14), C2 (10), C0 (8)
    if (isnan(a) || isnan(b)) {
        f->sw |= 0x4500u; // C3=1, C2=1, C0=1 (unordered)
    } else if (a > b) {
        // C3=0, C2=0, C0=0
    } else if (a < b) {
        f->sw |= 0x0100u; // C0=1
    } else {
        f->sw |= 0x4000u; // C3=1
    }
}

static inline uint32_t x87_lin(const cpu8086_t *c, int sr, uint16_t off) {
    return ((((uint32_t)c->sregs[sr] << 4) + (uint32_t)off) & 0xFFFFFu);
}

static inline uint16_t x87_rd16(const uint8_t *ram, const cpu8086_t *c, int sr, uint16_t off) {
    uint32_t a = x87_lin(c, sr, off);
    return (uint16_t)(ram[a] | ((uint16_t)ram[(a + 1u) & 0xFFFFFu] << 8));
}

static inline uint32_t x87_rd32(const uint8_t *ram, const cpu8086_t *c, int sr, uint16_t off) {
    return (uint32_t)x87_rd16(ram, c, sr, off) |
           ((uint32_t)x87_rd16(ram, c, sr, (uint16_t)(off + 2u)) << 16);
}

static inline uint64_t x87_rd64(const uint8_t *ram, const cpu8086_t *c, int sr, uint16_t off) {
    return (uint64_t)x87_rd32(ram, c, sr, off) |
           ((uint64_t)x87_rd32(ram, c, sr, (uint16_t)(off + 4u)) << 32);
}

static inline void x87_wr16(uint8_t *ram, const cpu8086_t *c, int sr, uint16_t off, uint16_t v) {
    uint32_t a = x87_lin(c, sr, off);
    ram[a] = (uint8_t)(v & 0xFFu);
    ram[(a + 1u) & 0xFFFFFu] = (uint8_t)(v >> 8);
}

static inline void x87_wr32(uint8_t *ram, const cpu8086_t *c, int sr, uint16_t off, uint32_t v) {
    x87_wr16(ram, c, sr, off, (uint16_t)(v & 0xFFFFu));
    x87_wr16(ram, c, sr, (uint16_t)(off + 2u), (uint16_t)(v >> 16));
}

static inline void x87_wr64(uint8_t *ram, const cpu8086_t *c, int sr, uint16_t off, uint64_t v) {
    x87_wr32(ram, c, sr, off, (uint32_t)(v & 0xFFFFFFFFu));
    x87_wr32(ram, c, sr, (uint16_t)(off + 4u), (uint32_t)(v >> 32));
}

// Intercepts FWAIT (9B) and x87 ESC (D8..DF, with optional segment override prefix).
// Returns true if an x87/FWAIT instruction was executed (c->ip already advanced).
static bool x87_try_step(x87_t *f, cpu8086_t *c, uint8_t *ram) {
    uint16_t ip = c->ip;
    int seg_ov = -1;
    uint8_t op = ram[x87_lin(c, CPU8086_CS, ip)];

    if (op == 0x9Bu) { // FWAIT
        c->ip = (uint16_t)(ip + 1u);
        return true;
    }

    int npfx = 0;
    while (npfx < 4 && (op == 0x26u || op == 0x2Eu || op == 0x36u || op == 0x3Eu)) {
        if (op == 0x26u) seg_ov = CPU8086_ES;
        else if (op == 0x2Eu) seg_ov = CPU8086_CS;
        else if (op == 0x36u) seg_ov = CPU8086_SS;
        else seg_ov = CPU8086_DS;
        ip = (uint16_t)(ip + 1u);
        op = ram[x87_lin(c, CPU8086_CS, ip)];
        npfx++;
    }
    if (op < 0xD8u || op > 0xDFu) return false;

    ip = (uint16_t)(ip + 1u);
    uint8_t modrm = ram[x87_lin(c, CPU8086_CS, ip)];
    ip = (uint16_t)(ip + 1u);
    uint8_t mod = (uint8_t)(modrm >> 6);
    uint8_t reg = (uint8_t)((modrm >> 3) & 7u);
    uint8_t rm  = (uint8_t)(modrm & 7u);

    int ea_seg = CPU8086_DS;
    uint16_t ea_off = 0;
    if (mod != 3u) {
        if (mod == 0u && rm == 6u) {
            ea_off = x87_rd16(ram, c, CPU8086_CS, ip);
            ip = (uint16_t)(ip + 2u);
        } else {
            switch (rm) {
            case 0: ea_off = (uint16_t)(c->regs[CPU8086_BX] + c->regs[CPU8086_SI]); break;
            case 1: ea_off = (uint16_t)(c->regs[CPU8086_BX] + c->regs[CPU8086_DI]); break;
            case 2: ea_off = (uint16_t)(c->regs[CPU8086_BP] + c->regs[CPU8086_SI]); ea_seg = CPU8086_SS; break;
            case 3: ea_off = (uint16_t)(c->regs[CPU8086_BP] + c->regs[CPU8086_DI]); ea_seg = CPU8086_SS; break;
            case 4: ea_off = c->regs[CPU8086_SI]; break;
            case 5: ea_off = c->regs[CPU8086_DI]; break;
            case 6: ea_off = c->regs[CPU8086_BP]; ea_seg = CPU8086_SS; break;
            case 7: ea_off = c->regs[CPU8086_BX]; break;
            }
            if (mod == 1u) {
                int8_t d8 = (int8_t)ram[x87_lin(c, CPU8086_CS, ip)];
                ip = (uint16_t)(ip + 1u);
                ea_off = (uint16_t)(ea_off + (uint16_t)(int16_t)d8);
            } else if (mod == 2u) {
                uint16_t d16 = x87_rd16(ram, c, CPU8086_CS, ip);
                ip = (uint16_t)(ip + 2u);
                ea_off = (uint16_t)(ea_off + d16);
            }
        }
        if (seg_ov >= 0) ea_seg = seg_ov;
    }

    c->ip = ip;
    f->insn_count++;

    // ---- Memory operand instructions (mod != 3) ----
    if (mod != 3u) {
        if (op == 0xD8u || op == 0xDCu) {
            double v;
            if (op == 0xD8u) {
                uint32_t b = x87_rd32(ram, c, ea_seg, ea_off);
                float fv = 0; memcpy(&fv, &b, 4); v = (double)fv;
            } else {
                uint64_t b = x87_rd64(ram, c, ea_seg, ea_off);
                memcpy(&v, &b, 8);
            }
            double *st0 = &f->regs[x87_idx(f, 0)];
            switch (reg) {
            case 0: *st0 = *st0 + v; break;
            case 1: *st0 = *st0 * v; break;
            case 2: x87_set_cc(f, *st0, v); break;
            case 3: x87_set_cc(f, *st0, v); (void)x87_pop(f); break;
            case 4: *st0 = *st0 - v; break;
            case 5: *st0 = v - *st0; break;
            case 6: *st0 = *st0 / v; break;
            case 7: *st0 = v / *st0; break;
            }
            return true;
        }
        if (op == 0xD9u) {
            switch (reg) {
            case 0: { // FLD m32fp
                uint32_t b = x87_rd32(ram, c, ea_seg, ea_off);
                float fv = 0; memcpy(&fv, &b, 4);
                x87_push(f, (double)fv);
                return true;
            }
            case 2: case 3: { // FST / FSTP m32fp
                double v = (reg == 3) ? x87_pop(f) : f->regs[x87_idx(f, 0)];
                float fv = (float)v;
                uint32_t b = 0; memcpy(&b, &fv, 4);
                x87_wr32(ram, c, ea_seg, ea_off, b);
                return true;
            }
            case 5: // FLDCW m16
                f->cw = x87_rd16(ram, c, ea_seg, ea_off);
                return true;
            case 7: // FNSTCW m16
                x87_wr16(ram, c, ea_seg, ea_off, f->cw);
                return true;
            default: break;
            }
        }
        if (op == 0xDAu || op == 0xDEu) {
            double v = (op == 0xDAu)
                ? (double)(int32_t)x87_rd32(ram, c, ea_seg, ea_off)
                : (double)(int16_t)x87_rd16(ram, c, ea_seg, ea_off);
            double *st0 = &f->regs[x87_idx(f, 0)];
            switch (reg) {
            case 0: *st0 = *st0 + v; break;
            case 1: *st0 = *st0 * v; break;
            case 2: x87_set_cc(f, *st0, v); break;
            case 3: x87_set_cc(f, *st0, v); (void)x87_pop(f); break;
            case 4: *st0 = *st0 - v; break;
            case 5: *st0 = v - *st0; break;
            case 6: *st0 = *st0 / v; break;
            case 7: *st0 = v / *st0; break;
            }
            return true;
        }
        if (op == 0xDBu) {
            switch (reg) {
            case 0: // FILD m32int
                x87_push(f, (double)(int32_t)x87_rd32(ram, c, ea_seg, ea_off));
                return true;
            case 2: case 3: { // FIST / FISTP m32int
                double v = x87_round_cw(f, (reg == 3) ? x87_pop(f) : f->regs[x87_idx(f, 0)]);
                int32_t iv = (int32_t)v;
                x87_wr32(ram, c, ea_seg, ea_off, (uint32_t)iv);
                return true;
            }
            default: break;
            }
        }
        if (op == 0xDDu) {
            switch (reg) {
            case 0: { // FLD m64fp
                uint64_t b = x87_rd64(ram, c, ea_seg, ea_off);
                double v = 0; memcpy(&v, &b, 8);
                x87_push(f, v);
                return true;
            }
            case 2: case 3: { // FST / FSTP m64fp
                double v = (reg == 3) ? x87_pop(f) : f->regs[x87_idx(f, 0)];
                uint64_t b = 0; memcpy(&b, &v, 8);
                x87_wr64(ram, c, ea_seg, ea_off, b);
                return true;
            }
            case 7: { // FNSTSW m16
                uint16_t sw = (uint16_t)((f->sw & (uint16_t)~0x3800u) | ((uint16_t)(f->top & 7u) << 11));
                x87_wr16(ram, c, ea_seg, ea_off, sw);
                return true;
            }
            default: break;
            }
        }
        if (op == 0xDFu) {
            switch (reg) {
            case 0: // FILD m16int
                x87_push(f, (double)(int16_t)x87_rd16(ram, c, ea_seg, ea_off));
                return true;
            case 2: case 3: { // FIST / FISTP m16int
                double v = x87_round_cw(f, (reg == 3) ? x87_pop(f) : f->regs[x87_idx(f, 0)]);
                int16_t iv = (int16_t)v;
                x87_wr16(ram, c, ea_seg, ea_off, (uint16_t)iv);
                return true;
            }
            case 5: // FILD m64int
                x87_push(f, (double)(int64_t)x87_rd64(ram, c, ea_seg, ea_off));
                return true;
            case 7: { // FISTP m64int
                double v = x87_round_cw(f, x87_pop(f));
                int64_t iv = (int64_t)v;
                x87_wr64(ram, c, ea_seg, ea_off, (uint64_t)iv);
                return true;
            }
            default: break;
            }
        }
        f->fault = true;
        snprintf(f->fault_msg, sizeof f->fault_msg, "unimplemented x87 mem op %02X /%u", op, reg);
        return true;
    }

    // ---- Register operand instructions (mod == 3) ----
    if (op == 0xD8u) {
        double a = f->regs[x87_idx(f, 0)], b = f->regs[x87_idx(f, rm)];
        switch (reg) {
        case 0: f->regs[x87_idx(f, 0)] = a + b; break;
        case 1: f->regs[x87_idx(f, 0)] = a * b; break;
        case 2: x87_set_cc(f, a, b); break;
        case 3: x87_set_cc(f, a, b); (void)x87_pop(f); break;
        case 4: f->regs[x87_idx(f, 0)] = a - b; break;
        case 5: f->regs[x87_idx(f, 0)] = b - a; break;
        case 6: f->regs[x87_idx(f, 0)] = a / b; break;
        case 7: f->regs[x87_idx(f, 0)] = b / a; break;
        }
        return true;
    }
    if (op == 0xD9u) {
        if (reg == 0) { x87_push(f, f->regs[x87_idx(f, rm)]); return true; } // FLD ST(i)
        if (reg == 1) { // FXCH ST(i)
            uint8_t i0 = x87_idx(f, 0), ii = x87_idx(f, rm);
            double t = f->regs[i0]; f->regs[i0] = f->regs[ii]; f->regs[ii] = t;
            bool tv = f->valid[i0]; f->valid[i0] = f->valid[ii]; f->valid[ii] = tv;
            return true;
        }
        if (modrm == 0xD0u) return true; // FNOP
        switch (modrm) {
        case 0xE0u: f->regs[x87_idx(f, 0)] = -f->regs[x87_idx(f, 0)]; return true; // FCHS
        case 0xE1u: f->regs[x87_idx(f, 0)] = fabs(f->regs[x87_idx(f, 0)]); return true; // FABS
        case 0xE4u: x87_set_cc(f, f->regs[x87_idx(f, 0)], 0.0); return true; // FTST
        case 0xE8u: x87_push(f, 1.0); return true; // FLD1
        case 0xE9u: x87_push(f, 3.32192809488736234787); return true; // FLDL2T
        case 0xEAu: x87_push(f, 1.44269504088896340736); return true; // FLDL2E
        case 0xEBu: x87_push(f, 3.14159265358979323846); return true; // FLDPI
        case 0xECu: x87_push(f, 0.30102999566398119521); return true; // FLDLG2
        case 0xEDu: x87_push(f, 0.69314718055994530942); return true; // FLDLN2
        case 0xEEu: x87_push(f, 0.0); return true; // FLDZ
        case 0xF0u: f->regs[x87_idx(f, 0)] = exp2(f->regs[x87_idx(f, 0)]) - 1.0; return true; // F2XM1
        case 0xF1u: { // FYL2X
            double x = x87_pop(f);
            f->regs[x87_idx(f, 0)] = f->regs[x87_idx(f, 0)] * log2(x);
            return true;
        }
        case 0xF2u: // FPTAN
            f->regs[x87_idx(f, 0)] = tan(f->regs[x87_idx(f, 0)]);
            x87_push(f, 1.0);
            return true;
        case 0xF3u: { // FPATAN
            double x = x87_pop(f);
            f->regs[x87_idx(f, 0)] = atan2(f->regs[x87_idx(f, 0)], x);
            return true;
        }
        case 0xF8u: // FPREM
            f->regs[x87_idx(f, 0)] = fmod(f->regs[x87_idx(f, 0)], f->regs[x87_idx(f, 1)]);
            f->sw &= (uint16_t)~0x0400u; // C2=0 (complete)
            return true;
        case 0xFAu: // FSQRT
            f->regs[x87_idx(f, 0)] = sqrt(f->regs[x87_idx(f, 0)]);
            return true;
        case 0xFCu: // FRNDINT
            f->regs[x87_idx(f, 0)] = x87_round_cw(f, f->regs[x87_idx(f, 0)]);
            return true;
        case 0xFDu: // FSCALE
            f->regs[x87_idx(f, 0)] = ldexp(f->regs[x87_idx(f, 0)], (int)trunc(f->regs[x87_idx(f, 1)]));
            return true;
        case 0xF5u: case 0xFBu: case 0xFEu: case 0xFFu:
            f->fault = true;
            snprintf(f->fault_msg, sizeof f->fault_msg, "387-only opcode D9 %02X not allowed on 8087/80287", modrm);
            return true;
        default: break;
        }
    }
    if (op == 0xDBu) {
        if (modrm == 0xE2u) { f->sw &= 0xFF00u; return true; } // FNCLEX
        if (modrm == 0xE3u) { x87_reset(f); return true; }     // FNINIT
        if (modrm == 0xE4u) {
            if (f->mode == X87_MODE_8087) {
                f->fault = true;
                snprintf(f->fault_msg, sizeof f->fault_msg, "FSETPM (DB E4) is illegal on 8087");
            }
            return true;
        }
    }
    if (op == 0xDCu) {
        double a = f->regs[x87_idx(f, rm)], b = f->regs[x87_idx(f, 0)];
        switch (reg) {
        case 0: f->regs[x87_idx(f, rm)] = a + b; return true;
        case 1: f->regs[x87_idx(f, rm)] = a * b; return true;
        case 4: f->regs[x87_idx(f, rm)] = b - a; return true; // FSUBR ST(i), ST(0)
        case 5: f->regs[x87_idx(f, rm)] = a - b; return true; // FSUB  ST(i), ST(0)
        case 6: f->regs[x87_idx(f, rm)] = b / a; return true; // FDIVR ST(i), ST(0)
        case 7: f->regs[x87_idx(f, rm)] = a / b; return true; // FDIV  ST(i), ST(0)
        default: break;
        }
    }
    if (op == 0xDDu) {
        if (reg == 0) { f->valid[x87_idx(f, rm)] = false; return true; } // FFREE ST(i)
        if (reg == 2) { f->regs[x87_idx(f, rm)] = f->regs[x87_idx(f, 0)]; f->valid[x87_idx(f, rm)] = true; return true; } // FST ST(i)
        if (reg == 3) { // FSTP ST(i)
            double v = f->regs[x87_idx(f, 0)];
            f->regs[x87_idx(f, rm)] = v;
            f->valid[x87_idx(f, rm)] = true;
            (void)x87_pop(f);
            return true;
        }
        if (reg == 4 || reg == 5) {
            f->fault = true;
            snprintf(f->fault_msg, sizeof f->fault_msg, "FUCOM/FUCOMP (DD %02X) is 387-only", modrm);
            return true;
        }
    }
    if (op == 0xDEu) {
        if (modrm == 0xD9u) { // FCOMPP
            double a = f->regs[x87_idx(f, 0)], b = f->regs[x87_idx(f, 1)];
            x87_set_cc(f, a, b);
            (void)x87_pop(f);
            (void)x87_pop(f);
            return true;
        }
        double a = f->regs[x87_idx(f, rm)], b = f->regs[x87_idx(f, 0)];
        switch (reg) {
        case 0: f->regs[x87_idx(f, rm)] = a + b; (void)x87_pop(f); return true; // FADDP
        case 1: f->regs[x87_idx(f, rm)] = a * b; (void)x87_pop(f); return true; // FMULP
        case 4: f->regs[x87_idx(f, rm)] = b - a; (void)x87_pop(f); return true; // FSUBRP
        case 5: f->regs[x87_idx(f, rm)] = a - b; (void)x87_pop(f); return true; // FSUBP
        case 6: f->regs[x87_idx(f, rm)] = b / a; (void)x87_pop(f); return true; // FDIVRP
        case 7: f->regs[x87_idx(f, rm)] = a / b; (void)x87_pop(f); return true; // FDIVP
        default: break;
        }
    }
    if (op == 0xDFu && modrm == 0xE0u) { // FNSTSW AX (80287+)
        if (f->mode == X87_MODE_8087) {
            f->fault = true;
            snprintf(f->fault_msg, sizeof f->fault_msg, "FNSTSW AX (DF E0) is illegal on 8087");
            return true;
        }
        uint16_t sw = (uint16_t)((f->sw & (uint16_t)~0x3800u) | ((uint16_t)(f->top & 7u) << 11));
        c->regs[CPU8086_AX] = sw;
        return true;
    }

    f->fault = true;
    snprintf(f->fault_msg, sizeof f->fault_msg, "unimplemented x87 reg op %02X %02X", op, modrm);
    return true;
}

#endif
