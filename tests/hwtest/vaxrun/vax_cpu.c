/*
 * vax_cpu.c - MicroVAX II (DC333 78032 CPU + 78132 FPU) Core Implementation
 *
 * Implements:
 * - Full VAX-11 / MicroVAX II 16-mode operand specifier decoder with demand-page rollback
 * - Integer (B/W/L/Q), Logical, Shift, Bitfield, Branch, Loop, CASE, INDEX
 * - Character String (MOVC3/5, CMPC3/5, LOCC, SKPC, SCANC, SPANC, MOVTC, MOVTUC)
 * - Queue (INSQUE, REMQUE, INSQHI, INSQTI, REMQHI, REMQTI)
 * - Procedure Call (CALLS, CALLG, RET, BSBB, BSBW, JSB, RSB)
 * - System / OS (CHMK/E/S/U, REI, LDPCTX, SVPCTX, PROBER/W, MTPR/MFPR, BIS/BICPSW)
 * - 78132 Floating Point (F-float, D-float, G-float arithmetic, convert, EMOD, POLY)
 * - MicroVAX II Interrupts (SISR 1..15, Console RX/TX IPL 20, ICCS 100Hz IPL 24, Q-bus)
 */
#include "vax_cpu.h"
#include <string.h>

/* =========================================================================
 * Operand Types & Sizes
 * ========================================================================= */
enum {
    OP_R  = 0,  /* Read value */
    OP_W  = 1,  /* Write destination */
    OP_M  = 2,  /* Read + Modify destination */
    OP_A  = 3,  /* Address only (no register/literal) */
    OP_VB = 4   /* Variable bitfield base (address or register, no literal) */
};

enum {
    SZ_B = 1,
    SZ_W = 2,
    SZ_L = 4,
    SZ_Q = 8,
    SZ_F = 14,  /* 4-byte F-float */
    SZ_D = 18,  /* 8-byte D-float */
    SZ_G = 28   /* 8-byte G-float */
};

typedef struct {
    bool is_reg;
    bool is_lit;
    uint8_t reg;
    uint32_t addr;
    uint64_t val;
} vax_op_t;

static inline uint32_t sz_bytes(int sz) {
    switch (sz) {
        case SZ_B: return 1u;
        case SZ_W: return 2u;
        case SZ_L: case SZ_F: return 4u;
        case SZ_Q: case SZ_D: case SZ_G: return 8u;
        default: return 4u;
    }
}

/* =========================================================================
 * Rollback & Fault Helpers
 * ========================================================================= */
static inline void rb_save(vax_cpu_t *cpu, uint8_t reg) {
    if (reg == VAX_PC) return;
    for (int i = 0; i < cpu->rb_count; i++) {
        if (cpu->rb[i].reg == reg) return; /* Already saved original value */
    }
    if (cpu->rb_count < VAX_MAX_ROLLBACK) {
        cpu->rb[cpu->rb_count].reg = reg;
        cpu->rb[cpu->rb_count].old_val = cpu->r[reg];
        cpu->rb_count++;
    }
}

static void rb_undo(vax_cpu_t *cpu) {
    for (int i = cpu->rb_count - 1; i >= 0; i--) {
        cpu->r[cpu->rb[i].reg] = cpu->rb[i].old_val;
    }
    cpu->rb_count = 0;
    cpu->r[VAX_PC] = cpu->inst_pc;
}

void vax_raise_fault(vax_cpu_t *cpu, uint32_t vec, int pcnt,
                     uint32_t p1, uint32_t p2, bool is_trap) {
    if (cpu->fault.active) return; /* Latch first fault only */
    cpu->fault.active = true;
    cpu->fault.vector = vec;
    cpu->fault.param_count = pcnt;
    cpu->fault.param1 = p1;
    cpu->fault.param2 = p2;
    cpu->fault.is_trap = is_trap;
}

static inline void set_mode_is(vax_cpu_t *cpu, uint32_t new_mode, bool new_is) {
    uint32_t old_is = (cpu->psl & PSL_IS) ? 1u : 0u;
    uint32_t old_mode = PSL_GET_CUR(cpu->psl);
    uint32_t old_idx = old_is ? VAX_STK_ISP : old_mode;
    uint32_t new_idx = new_is ? VAX_STK_ISP : (new_mode & 3u);
    if (old_idx != new_idx) {
        cpu->stk[old_idx] = cpu->r[VAX_SP];
        cpu->r[VAX_SP] = cpu->stk[new_idx];
    }
    cpu->psl = (cpu->psl & ~(PSL_CUR_MASK | PSL_IS)) |
               ((new_mode & 3u) << PSL_CUR_SHIFT) |
               (new_is ? PSL_IS : 0u);
}

/* =========================================================================
 * Interrupt & Exception Delivery
 * ========================================================================= */
void vax_eval_int(vax_cpu_t *cpu) {
    uint8_t best_ipl = 0;
    uint32_t best_vec = 0;
    int best_src = 0;

    /* Interval Clock (IPL 24, SCB 0xC0) */
    if (cpu->clock_pending && (cpu->iccs & ICCS_IE)) {
        best_ipl = 24;
        best_vec = SCB_CLOCK;
        best_src = 2;
    }

    int best_qdev = -1;
    /* Q-bus Device Interrupts (IPL 20..23) */
    if (cpu->bus) {
        for (int i = 0; i < cpu->bus->qdev_count; i++) {
            if (cpu->bus->qdevs[i].poll_irq) {
                uint32_t qvec = 0;
                uint8_t qipl = cpu->bus->qdevs[i].poll_irq(cpu->bus->qdevs[i].ctx, &qvec);
                if (qipl > best_ipl) {
                    best_ipl = qipl;
                    best_vec = qvec;
                    best_src = 5;
                    best_qdev = i;
                }
            }
        }
    }

    /* Console RX / TX (IPL 20) */
    if (20 > best_ipl) {
        if ((cpu->rxcs & (CON_CSR_IE | CON_CSR_DONE)) == (CON_CSR_IE | CON_CSR_DONE)) {
            best_ipl = 20;
            best_vec = SCB_CON_RX;
            best_src = 3;
        } else if (cpu->tx_int_pending && (cpu->txcs & CON_CSR_IE)) {
            best_ipl = 20;
            best_vec = SCB_CON_TX;
            best_src = 4;
        }
    }

    /* Software Interrupts (IPL 15 down to 1) */
    if (cpu->sisr && best_ipl < 15) {
        for (int ipl = 15; ipl >= 1; ipl--) {
            if ((cpu->sisr & (1u << ipl)) && (uint8_t)ipl > best_ipl) {
                best_ipl = (uint8_t)ipl;
                best_vec = SCB_SW_BASE + (uint32_t)ipl * 4u;
                best_src = 1;
                break;
            }
        }
    }

    cpu->pending_ipl  = best_ipl;
    cpu->pending_vec  = best_vec;
    cpu->pending_src  = best_src;
    cpu->pending_qdev = best_qdev;
}

static bool push_exc_frame(vax_cpu_t *cpu, uint32_t scb_off, bool is_interrupt,
                           uint8_t new_ipl, int pcnt, uint32_t p1, uint32_t p2) {
    uint32_t scb_pa = (cpu->scbb & ~0x1FFu) + scb_off;
    uint32_t vec = vax_phys_read32(cpu->bus, scb_pa);
    uint32_t vbits = vec & 3u;
    if (vbits == 2u || vbits == 3u) {
        cpu->stop_reason = VAX_STOP_WCS_SCB;
        cpu->halt_pc = cpu->r[VAX_PC];
        return false;
    }

    uint32_t old_psl = cpu->psl;
    uint32_t old_pc  = cpu->r[VAX_PC];
    uint32_t old_mode = PSL_GET_CUR(old_psl);
    bool old_is = (old_psl & PSL_IS) != 0;

    bool target_is = (vbits == 1u) || old_is || is_interrupt;
    if (is_interrupt && vbits == 0u && !old_is) {
        /* Standard VAX: vector bit 0 == 0 uses KSP unless already on IS;
         * however, hardware interrupts normally have bit 0 == 1 in SCB. */
        target_is = old_is;
    }

    set_mode_is(cpu, VAX_MODE_K, target_is);

    /* Push PSL, PC, and optional parameters onto Kernel/Interrupt stack */
    uint32_t sp = cpu->r[VAX_SP];
    cpu->fault.active = false;
    sp -= 4u; vax_write32_mode(cpu, sp, old_psl, VAX_MODE_K);
    sp -= 4u; vax_write32_mode(cpu, sp, old_pc,  VAX_MODE_K);
    if (pcnt == 2) {
        sp -= 4u; vax_write32_mode(cpu, sp, p2, VAX_MODE_K);
        sp -= 4u; vax_write32_mode(cpu, sp, p1, VAX_MODE_K);
    } else if (pcnt == 1) {
        sp -= 4u; vax_write32_mode(cpu, sp, p1, VAX_MODE_K);
    }

    if (cpu->fault.active) {
        /* Double fault on kernel stack -> KSNV HALT */
        cpu->fault.active = false;
        cpu->stop_reason = VAX_STOP_KSNV;
        cpu->halt_pc = old_pc;
        return false;
    }

    cpu->r[VAX_SP] = sp;
    cpu->r[VAX_PC] = vec & ~3u;

    uint32_t eff_ipl = is_interrupt ? (uint32_t)new_ipl : PSL_GET_IPL(old_psl);
    uint32_t prv = is_interrupt ? 0u : old_mode;
    cpu->psl = (target_is ? PSL_IS : 0u) |
               (VAX_MODE_K << PSL_CUR_SHIFT) |
               (prv << PSL_PRV_SHIFT) |
               ((eff_ipl & 0x1Fu) << PSL_IPL_SHIFT);
    vax_eval_int(cpu);
    return true;
}

static bool push_mchk_frame(vax_cpu_t *cpu, uint32_t mchk_code, uint32_t mchk_va) {
    /* KA630 (MicroVAX II) Machine Check stack frame (4.3BSD ka630.c):
     *   0(sp): byte count = 0x0C (12 bytes of mchk parameters)
     *   4(sp): mchk_code (0x82 = read bus error, 0x80 = write bus error)
     *   8(sp): most recent virtual address
     *  12(sp): internal state (PSL/mode summary)
     *  16(sp): saved PC
     *  20(sp): saved PSL
     */
    uint32_t scb_pa = (cpu->scbb & ~0x1FFu) + SCB_MCHK;
    uint32_t vec = vax_phys_read32(cpu->bus, scb_pa);
    if (cpu->bus->nxm_fault) { /* No memory behind the SCB (the ROM sizes memory this way) */
        cpu->bus->nxm_fault = false;
        cpu->stop_reason = VAX_STOP_DBL_ERR;
        cpu->halt_pc = cpu->r[VAX_PC];
        return false;
    }
    uint32_t vbits = vec & 3u;
    if (vbits == 2u || vbits == 3u) {
        cpu->stop_reason = VAX_STOP_WCS_SCB;
        cpu->halt_pc = cpu->r[VAX_PC];
        return false;
    }

    uint32_t old_psl = cpu->psl;
    uint32_t old_pc  = cpu->r[VAX_PC];
    uint32_t old_mode = PSL_GET_CUR(old_psl);
    set_mode_is(cpu, VAX_MODE_K, true);

    uint32_t sp = cpu->r[VAX_SP];
    cpu->fault.active = false;
    sp -= 4u; vax_write32_mode(cpu, sp, old_psl,   VAX_MODE_K);
    sp -= 4u; vax_write32_mode(cpu, sp, old_pc,    VAX_MODE_K);
    sp -= 4u; vax_write32_mode(cpu, sp, old_psl,   VAX_MODE_K);
    sp -= 4u; vax_write32_mode(cpu, sp, mchk_va,   VAX_MODE_K);
    sp -= 4u; vax_write32_mode(cpu, sp, mchk_code, VAX_MODE_K);
    sp -= 4u; vax_write32_mode(cpu, sp, 0x0Cu,     VAX_MODE_K);

    if (cpu->fault.active) {
        cpu->fault.active = false;
        cpu->stop_reason = VAX_STOP_KSNV;
        cpu->halt_pc = old_pc;
        return false;
    }

    cpu->r[VAX_SP] = sp;
    cpu->r[VAX_PC] = vec & ~3u;
    cpu->psl = PSL_IS | (VAX_MODE_K << PSL_CUR_SHIFT) |
               (old_mode << PSL_PRV_SHIFT) | (31u << PSL_IPL_SHIFT);
    vax_eval_int(cpu);
    return true;
}

static bool deliver_pending_fault(vax_cpu_t *cpu) {
    vax_fault_t f = cpu->fault;
    cpu->fault.active = false;
    if (!f.is_trap) {
        rb_undo(cpu);
        cpu->psl &= ~PSL_TP;
    }
    if (cpu->dbg) {
        vax_dbg_on_exc(cpu->dbg, f.vector, cpu->r[VAX_PC],
                       f.param_count, f.param1, f.param2, f.is_trap);
    }
    return push_exc_frame(cpu, f.vector, false, 0, f.param_count, f.param1, f.param2);
}

static bool deliver_pending_interrupt(vax_cpu_t *cpu) {
    uint8_t ipl = cpu->pending_ipl;
    uint32_t vec = cpu->pending_vec;
    int src = cpu->pending_src;
    if (cpu->dbg) {
        vax_dbg_on_int(cpu->dbg, vec, ipl, cpu->r[VAX_PC]);
    }

    if (src == 1) {
        cpu->sisr &= ~(1u << ipl);
    } else if (src == 2) {
        cpu->clock_pending = false;
    } else if (src == 4) {
        cpu->tx_int_pending = false;
    } else if (src == 5 && cpu->bus && cpu->pending_qdev >= 0 &&
               cpu->pending_qdev < cpu->bus->qdev_count) {
        vax_qbus_dev_t *qd = &cpu->bus->qdevs[cpu->pending_qdev];
        if (qd->ack_irq) qd->ack_irq(qd->ctx);
    }
    /* Console RX/TX stay asserted until RXDB read / TXDB written or IE cleared */
    return push_exc_frame(cpu, vec, true, ipl, 0, 0, 0);
}

/* =========================================================================
 * CPU Lifecycle
 * ========================================================================= */
void vax_cpu_init(vax_cpu_t *cpu, vax_bus_t *bus) {
    memset(cpu, 0, sizeof(*cpu));
    cpu->bus = bus;
    cpu->clock_period = 10000u; /* ~100 Hz tick cadence */
    cpu->trap_unimpl_to_scb = true;
    vax_cpu_reset(cpu);
}

void vax_cpu_reset(vax_cpu_t *cpu) {
    memset(cpu->r, 0, sizeof(cpu->r));
    memset(cpu->stk, 0, sizeof(cpu->stk));
    cpu->psl = PSL_IS | (31u << PSL_IPL_SHIFT); /* Kernel, IS=1, IPL=31 */
    cpu->p0br = 0; cpu->p0lr = 0;
    cpu->p1br = 0; cpu->p1lr = 0;
    cpu->sbr  = 0; cpu->slr  = 0;
    cpu->mapen = 0;
    cpu->pcbb = 0;
    cpu->scbb = 0;
    cpu->astlvl = 4; /* No pending AST */
    cpu->sisr = 0;
    cpu->iccs = 0;
    cpu->pme  = 0;
    cpu->rxcs = 0;
    cpu->rxdb = 0;
    cpu->txcs = CON_CSR_DONE; /* Transmitter ready at reset */
    cpu->txdb = 0;
    cpu->tx_delay = 0;
    cpu->tx_int_pending = false;
    cpu->clock_pending = false;
    cpu->clock_div = 0;
    cpu->rtc_sub_ticks = 0;
    cpu->fault.active = false;
    cpu->rb_count = 0;
    cpu->stop_reason = VAX_STOP_NONE;
    cpu->rom_console = false;
    cpu->prefetched = false;
    cpu->savisp = 0; cpu->savpc = 0; cpu->savpsl = 0;
    cpu->inst_count = 0;
    vax_tlb_invalidate_all(cpu);
    vax_eval_int(cpu);
}

void vax_cpu_set_console(vax_cpu_t *cpu, const vax_console_ops_t *con) {
    if (con) cpu->con = *con;
    else memset(&cpu->con, 0, sizeof(cpu->con));
}

void vax_cpu_set_debugger(vax_cpu_t *cpu, vax_dbg_t *dbg) {
    cpu->dbg = dbg;
}

void vax_cpu_console_rx(vax_cpu_t *cpu, uint8_t ch) {
    cpu->rxdb = (uint32_t)ch;
    cpu->rxcs |= CON_CSR_DONE;
    vax_eval_int(cpu);
}

void vax_cpu_clock_tick(vax_cpu_t *cpu) {
    if (cpu->iccs & ICCS_IE) {
        cpu->clock_pending = true;
        vax_eval_int(cpu);
    }
}

/* =========================================================================
 * Instruction Stream Fetch
 * ========================================================================= */
static inline uint8_t fetch8(vax_cpu_t *cpu) {
    uint8_t v = vax_read8(cpu, cpu->r[VAX_PC]);
    if (!cpu->fault.active) cpu->r[VAX_PC] += 1u;
    return v;
}

static inline uint16_t fetch16(vax_cpu_t *cpu) {
    uint16_t v = vax_read16(cpu, cpu->r[VAX_PC]);
    if (!cpu->fault.active) cpu->r[VAX_PC] += 2u;
    return v;
}

static inline uint32_t fetch32(vax_cpu_t *cpu) {
    uint32_t v = vax_read32(cpu, cpu->r[VAX_PC]);
    if (!cpu->fault.active) cpu->r[VAX_PC] += 4u;
    return v;
}

/* =========================================================================
 * VAX 16-Mode Operand Specifier Decoder
 * ========================================================================= */
static uint64_t read_mem_sz(vax_cpu_t *cpu, uint32_t addr, int sz) {
    switch (sz) {
        case SZ_B: return (uint64_t)vax_read8(cpu, addr);
        case SZ_W: return (uint64_t)vax_read16(cpu, addr);
        case SZ_L: case SZ_F: return (uint64_t)vax_read32(cpu, addr);
        case SZ_Q: case SZ_D: case SZ_G: return vax_read64(cpu, addr);
        default: return 0;
    }
}

static void write_mem_sz(vax_cpu_t *cpu, uint32_t addr, int sz, uint64_t val) {
    switch (sz) {
        case SZ_B: vax_write8(cpu, addr, (uint8_t)val); break;
        case SZ_W: vax_write16(cpu, addr, (uint16_t)val); break;
        case SZ_L: case SZ_F: vax_write32(cpu, addr, (uint32_t)val); break;
        case SZ_Q: case SZ_D: case SZ_G: vax_write64(cpu, addr, val); break;
        default: break;
    }
}

static uint64_t read_reg_sz(const vax_cpu_t *cpu, uint8_t reg, int sz) {
    switch (sz) {
        case SZ_B: return (uint64_t)(cpu->r[reg] & 0xFFu);
        case SZ_W: return (uint64_t)(cpu->r[reg] & 0xFFFFu);
        case SZ_L: case SZ_F: return (uint64_t)cpu->r[reg];
        case SZ_Q: case SZ_D: case SZ_G:
            return (uint64_t)cpu->r[reg] | ((uint64_t)cpu->r[(reg + 1u) & 15u] << 32);
        default: return 0;
    }
}

static void write_op(vax_cpu_t *cpu, const vax_op_t *op, int sz, uint64_t val) {
    if (op->is_reg) {
        uint8_t r = op->reg;
        switch (sz) {
            case SZ_B:
                cpu->r[r] = (cpu->r[r] & 0xFFFFFF00u) | (uint32_t)(val & 0xFFu);
                break;
            case SZ_W:
                cpu->r[r] = (cpu->r[r] & 0xFFFF0000u) | (uint32_t)(val & 0xFFFFu);
                break;
            case SZ_L: case SZ_F:
                cpu->r[r] = (uint32_t)val;
                break;
            case SZ_Q: case SZ_D: case SZ_G:
                cpu->r[r] = (uint32_t)(val & 0xFFFFFFFFu);
                cpu->r[(r + 1u) & 15u] = (uint32_t)(val >> 32);
                break;
            default: break;
        }
    } else {
        write_mem_sz(cpu, op->addr, sz, val);
    }
}

static bool decode_op(vax_cpu_t *cpu, int op_type, int sz, vax_op_t *out) {
    memset(out, 0, sizeof(*out));
    uint8_t spec = fetch8(cpu);
    if (cpu->fault.active) return false;

    uint32_t bytes = sz_bytes(sz);
    uint8_t mode = spec >> 4;
    uint8_t reg  = spec & 0x0Fu;

    /* Modes 0..3: Short Literal */
    if (mode < 4u) {
        if (op_type != OP_R) {
            vax_raise_fault(cpu, SCB_RESADDR, 0, 0, 0, false);
            return false;
        }
        uint8_t lit = spec & 0x3Fu;
        out->is_lit = true;
        if (sz == SZ_F)      out->val = (uint64_t)vax_lit_to_f(lit);
        else if (sz == SZ_D) out->val = vax_lit_to_d(lit);
        else if (sz == SZ_G) out->val = vax_lit_to_g(lit);
        else                 out->val = (uint64_t)lit;
        return true;
    }

    /* Mode 4: Indexed [Rx] */
    bool indexed = false;
    uint32_t idx_offset = 0;
    if (mode == 4u) {
        if (reg == VAX_PC) {
            vax_raise_fault(cpu, SCB_RESADDR, 0, 0, 0, false);
            return false;
        }
        indexed = true;
        idx_offset = cpu->r[reg] * ((op_type == OP_VB) ? 1u : bytes);
        spec = fetch8(cpu);
        if (cpu->fault.active) return false;
        mode = spec >> 4;
        reg  = spec & 0x0Fu;
        /* Base of indexed mode cannot be literal, indexed, or register */
        if (mode <= 5u) {
            vax_raise_fault(cpu, SCB_RESADDR, 0, 0, 0, false);
            return false;
        }
    }

    /* Mode 5: Register Rn */
    if (mode == 5u) {
        if (op_type == OP_A) {
            vax_raise_fault(cpu, SCB_RESADDR, 0, 0, 0, false);
            return false;
        }
        if (bytes == 8u && reg == VAX_PC) {
            vax_raise_fault(cpu, SCB_RESADDR, 0, 0, 0, false);
            return false;
        }
        out->is_reg = true;
        out->reg = reg;
        if (op_type == OP_R || op_type == OP_M) {
            out->val = read_reg_sz(cpu, reg, sz);
        }
        return true;
    }

    /* Memory Addressing Modes 6..15 */
    uint32_t addr = 0;
    uint32_t step = (op_type == OP_VB) ? 1u : bytes;
    switch (mode) {
        case 6u: /* (Rn) Register Deferred */
            addr = cpu->r[reg];
            break;
        case 7u: /* -(Rn) Autodecrement */
            if (reg == VAX_PC) {
                vax_raise_fault(cpu, SCB_RESADDR, 0, 0, 0, false);
                return false;
            }
            rb_save(cpu, reg);
            cpu->r[reg] -= step;
            addr = cpu->r[reg];
            break;
        case 8u: /* (Rn)+ Autoincrement / Immediate (if Rn==PC) */
            addr = cpu->r[reg];
            rb_save(cpu, reg);
            cpu->r[reg] += step;
            break;
        case 9u: { /* @(Rn)+ Autoincrement Deferred / Absolute (if Rn==PC) */
            uint32_t ptr = cpu->r[reg];
            rb_save(cpu, reg);
            cpu->r[reg] += 4u;
            addr = vax_read32(cpu, ptr);
            if (cpu->fault.active) return false;
            break;
        }
        case 10u: { /* B^disp(Rn) */
            int32_t d = (int32_t)(int8_t)fetch8(cpu);
            if (cpu->fault.active) return false;
            addr = cpu->r[reg] + (uint32_t)d;
            break;
        }
        case 11u: { /* @B^disp(Rn) */
            int32_t d = (int32_t)(int8_t)fetch8(cpu);
            if (cpu->fault.active) return false;
            addr = vax_read32(cpu, cpu->r[reg] + (uint32_t)d);
            if (cpu->fault.active) return false;
            break;
        }
        case 12u: { /* W^disp(Rn) */
            int32_t d = (int32_t)(int16_t)fetch16(cpu);
            if (cpu->fault.active) return false;
            addr = cpu->r[reg] + (uint32_t)d;
            break;
        }
        case 13u: { /* @W^disp(Rn) */
            int32_t d = (int32_t)(int16_t)fetch16(cpu);
            if (cpu->fault.active) return false;
            addr = vax_read32(cpu, cpu->r[reg] + (uint32_t)d);
            if (cpu->fault.active) return false;
            break;
        }
        case 14u: { /* L^disp(Rn) */
            uint32_t d = fetch32(cpu);
            if (cpu->fault.active) return false;
            addr = cpu->r[reg] + d;
            break;
        }
        case 15u: { /* @L^disp(Rn) */
            uint32_t d = fetch32(cpu);
            if (cpu->fault.active) return false;
            addr = vax_read32(cpu, cpu->r[reg] + d);
            if (cpu->fault.active) return false;
            break;
        }
        default:
            return false;
    }

    if (indexed) {
        addr += idx_offset;
    }
    out->addr = addr;

    if (op_type == OP_R || op_type == OP_M) {
        out->val = read_mem_sz(cpu, addr, sz);
        if (cpu->fault.active) return false;
    }
    return true;
}

/* =========================================================================
 * Condition Code Helpers
 * ========================================================================= */
static inline void set_cc_nz(vax_cpu_t *cpu, uint32_t val, uint32_t sign_bit) {
    uint32_t cc = cpu->psl & PSL_C; /* Preserve C, clear V */
    if (val == 0) cc |= PSL_Z;
    if (val & sign_bit) cc |= PSL_N;
    cpu->psl = (cpu->psl & ~PSL_CC_MASK) | cc;
}

static inline void set_cc_full(vax_cpu_t *cpu, uint32_t cc) {
    cpu->psl = (cpu->psl & ~PSL_CC_MASK) | (cc & PSL_CC_MASK);
}

static inline void check_iv_trap(vax_cpu_t *cpu) {
    if ((cpu->psl & (PSL_V | PSL_IV)) == (PSL_V | PSL_IV)) {
        vax_raise_fault(cpu, SCB_ARITH, 1, ARITH_INTOVF, 0, true);
    }
}

/* =========================================================================
 * IPR Access (MTPR / MFPR)
 * ========================================================================= */
static void exec_mtpr(vax_cpu_t *cpu, uint32_t val, uint32_t reg) {
    if (PSL_GET_CUR(cpu->psl) != VAX_MODE_K) {
        vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
        return;
    }
    if (cpu->dbg && (cpu->dbg->log_mask & VAX_LOG_IPR)) {
        vax_dbg_on_ipr(cpu->dbg, true, reg, val, cpu->inst_pc);
    }
    switch (reg) {
        case IPR_KSP:
            if (!(cpu->psl & PSL_IS)) cpu->r[VAX_SP] = val;
            else cpu->stk[VAX_STK_KSP] = val;
            break;
        case IPR_ESP: cpu->stk[VAX_STK_ESP] = val; break;
        case IPR_SSP: cpu->stk[VAX_STK_SSP] = val; break;
        case IPR_USP: cpu->stk[VAX_STK_USP] = val; break;
        case IPR_ISP:
            if (cpu->psl & PSL_IS) cpu->r[VAX_SP] = val;
            else cpu->stk[VAX_STK_ISP] = val;
            break;
        case IPR_P0BR:
            cpu->p0br = val & 0xFFFFFFFCu;
            vax_tlb_invalidate_proc(cpu);
            break;
        case IPR_P0LR:
            cpu->p0lr = val & 0x003FFFFFu;
            vax_tlb_invalidate_proc(cpu);
            break;
        case IPR_P1BR:
            cpu->p1br = val & 0xFFFFFFFCu;
            vax_tlb_invalidate_proc(cpu);
            break;
        case IPR_P1LR:
            cpu->p1lr = val & 0x003FFFFFu;
            vax_tlb_invalidate_proc(cpu);
            break;
        case IPR_SBR:
            cpu->sbr = val & 0x3FFFFFFCu;
            vax_tlb_invalidate_all(cpu);
            break;
        case IPR_SLR:
            cpu->slr = val & 0x003FFFFFu;
            vax_tlb_invalidate_all(cpu);
            break;
        case IPR_PCBB:
            cpu->pcbb = val & 0x3FFFFFFCu;
            break;
        case IPR_SCBB:
            cpu->scbb = val & 0x3FFFFE00u;
            break;
        case IPR_IPL:
            cpu->psl = (cpu->psl & ~PSL_IPL_MASK) | ((val & 0x1Fu) << PSL_IPL_SHIFT);
            vax_eval_int(cpu);
            break;
        case IPR_ASTLVL:
            if (val > 4u) {
                vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
                return;
            }
            cpu->astlvl = val;
            break;
        case IPR_SIRR:
            if (val >= 1u && val <= 15u) {
                cpu->sisr |= (1u << val);
                vax_eval_int(cpu);
            } else if (val > 15u) {
                vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
                return;
            }
            break;
        case IPR_SISR:
            cpu->sisr = val & 0x0000FFFEu;
            vax_eval_int(cpu);
            break;
        case IPR_ICCS:
            cpu->iccs = val & ICCS_IE;
            if (!(cpu->iccs & ICCS_IE)) cpu->clock_pending = false;
            vax_eval_int(cpu);
            break;
        case IPR_RXCS:
            cpu->rxcs = (cpu->rxcs & ~CON_CSR_IE) | (val & CON_CSR_IE);
            vax_eval_int(cpu);
            break;
        case IPR_TXCS: {
            bool was_ie = (cpu->txcs & CON_CSR_IE) != 0;
            cpu->txcs = (cpu->txcs & ~CON_CSR_IE) | (val & CON_CSR_IE);
            if (!(cpu->txcs & CON_CSR_IE)) {
                cpu->tx_int_pending = false;
            } else if (!was_ie && (cpu->txcs & CON_CSR_DONE)) {
                cpu->tx_int_pending = true;
            }
            vax_eval_int(cpu);
            break;
        }
        case IPR_TXDB:
            cpu->txdb = val & 0xFFu;
            if (cpu->con.tx_char) {
                cpu->con.tx_char(cpu->con.ctx, (uint8_t)(val & 0xFFu));
            }
            /* Brief busy period then ready again */
            cpu->txcs &= ~CON_CSR_DONE;
            cpu->tx_int_pending = false;
            cpu->tx_delay = 8u;
            vax_eval_int(cpu);
            break;
        case IPR_MSER:
            if (cpu->bus) {
                cpu->bus->mser &= ~(val & MSER_W1C_MASK);
                cpu->bus->mser = (cpu->bus->mser & ~0x07u) | (val & 0x07u);
            }
            break;
        case IPR_IORESET:
            if (cpu->bus) vax_bus_ioreset(cpu->bus);
            break;
        case IPR_MAPEN:
            /* The 78032 has already prefetched the following instruction (normally a JMP to the
             * new address), and the KA630 ROM relies on it: turning on, it comes from the
             * physical PC; turning off, mapping stays on until it has been executed. */
            cpu->prefetched = (val & 1u) != cpu->mapen;
            cpu->mapen_next = (val & 1u) != 0u;
            vax_tlb_invalidate_all(cpu);
            if (cpu->prefetched && cpu->mapen_next) {
                vax_tlb_map_prefetched(cpu);
                cpu->mapen = 1u;
            }
            break;
        case IPR_TBIA:
            vax_tlb_invalidate_all(cpu);
            break;
        case IPR_TBIS:
            vax_tlb_invalidate_single(cpu, val);
            break;
        case IPR_PME:
            cpu->pme = val & 1u;
            break;
        case IPR_TBCHK:
            /* VAX SRM: N=0, Z=0, V=(VA in TB), C preserved */
            cpu->psl = (cpu->psl & ~(PSL_N | PSL_Z | PSL_V)) |
                       (vax_tlb_check(cpu, val) ? PSL_V : 0u);
            return;
        case IPR_NICR:
        case IPR_ICR:
        case IPR_TODR:
        case IPR_RXDB:
        case IPR_SID:
            /* Read-only or unimplemented on uVAX II: ignored */
            break;
        default:
            /* Unknown IPRs on uVAX II are no-ops or resop; stay permissive for ROM/OS probes */
            break;
    }
    set_cc_nz(cpu, val, 0x80000000u);
}

static uint32_t exec_mfpr(vax_cpu_t *cpu, uint32_t reg) {
    if (PSL_GET_CUR(cpu->psl) != VAX_MODE_K) {
        vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
        return 0;
    }
    uint32_t val = 0;
    switch (reg) {
        case IPR_KSP:    val = (cpu->psl & PSL_IS) ? cpu->stk[VAX_STK_KSP] : cpu->r[VAX_SP]; break;
        case IPR_ESP:    val = cpu->stk[VAX_STK_ESP]; break;
        case IPR_SSP:    val = cpu->stk[VAX_STK_SSP]; break;
        case IPR_USP:    val = cpu->stk[VAX_STK_USP]; break;
        case IPR_ISP:    val = (cpu->psl & PSL_IS) ? cpu->r[VAX_SP] : cpu->stk[VAX_STK_ISP]; break;
        case IPR_P0BR:   val = cpu->p0br; break;
        case IPR_P0LR:   val = cpu->p0lr; break;
        case IPR_P1BR:   val = cpu->p1br; break;
        case IPR_P1LR:   val = cpu->p1lr; break;
        case IPR_SBR:    val = cpu->sbr; break;
        case IPR_SLR:    val = cpu->slr; break;
        case IPR_PCBB:   val = cpu->pcbb; break;
        case IPR_SCBB:   val = cpu->scbb; break;
        case IPR_IPL:    val = PSL_GET_IPL(cpu->psl); break;
        case IPR_ASTLVL: val = cpu->astlvl; break;
        case IPR_SISR:   val = cpu->sisr; break;
        case IPR_ICCS:   val = cpu->iccs; break;
        case IPR_RXCS:   val = cpu->rxcs; break;
        case IPR_RXDB:
            val = cpu->rxdb;
            cpu->rxcs &= ~CON_CSR_DONE;
            vax_eval_int(cpu);
            break;
        case IPR_TXCS:   val = cpu->txcs; break;
        case IPR_TXDB:   val = 0; break;
        case IPR_MSER:   val = cpu->bus ? cpu->bus->mser : 0; break;
        case IPR_SAVISP: val = cpu->savisp; break;
        case IPR_SAVPC:  val = cpu->savpc; break;
        case IPR_SAVPSL: val = cpu->savpsl; break;
        case IPR_MAPEN:  val = cpu->mapen; break;
        case IPR_PME:    val = cpu->pme; break;
        case IPR_SID:    val = UVAX2_SID; break;
        default:         val = 0; break;
    }
    if (cpu->dbg && (cpu->dbg->log_mask & VAX_LOG_IPR)) {
        vax_dbg_on_ipr(cpu->dbg, false, reg, val, cpu->inst_pc);
    }
    return val;
}

/* =========================================================================
 * Bitfield Helpers
 * ========================================================================= */
static bool bitfield_read(vax_cpu_t *cpu, int32_t pos, uint32_t size,
                          const vax_op_t *base, uint32_t *out_val) {
    if (size > 32u) {
        vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
        return false;
    }
    if (size == 0u) {
        *out_val = 0u;
        return true;
    }
    uint64_t mask = (size == 32u) ? 0xFFFFFFFFull : ((1ull << size) - 1ull);
    if (base->is_reg) {
        if (pos < 0 || pos > 31) {
            vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
            return false;
        }
        uint64_t q = (uint64_t)cpu->r[base->reg] |
                     ((uint64_t)cpu->r[(base->reg + 1u) & 15u] << 32);
        *out_val = (uint32_t)((q >> (uint32_t)pos) & mask);
        return true;
    }
    int32_t byte_off = (pos >= 0) ? (pos >> 3) : -(((-pos) + 7) >> 3);
    uint32_t bit_off = (uint32_t)(pos - (byte_off << 3));
    uint32_t addr = base->addr + (uint32_t)byte_off;
    uint32_t nbytes = (bit_off + size + 7u) >> 3;
    uint64_t q = 0;
    for (uint32_t i = 0; i < nbytes; i++) {
        uint8_t b = vax_read8(cpu, addr + i);
        if (cpu->fault.active) return false;
        q |= (uint64_t)b << (i * 8u);
    }
    *out_val = (uint32_t)((q >> bit_off) & mask);
    return true;
}

static bool bitfield_write(vax_cpu_t *cpu, int32_t pos, uint32_t size,
                           const vax_op_t *base, uint32_t val) {
    if (size > 32u) {
        vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
        return false;
    }
    if (size == 0u) return true;
    uint64_t mask = (size == 32u) ? 0xFFFFFFFFull : ((1ull << size) - 1ull);
    if (base->is_reg) {
        if (pos < 0 || pos > 31) {
            vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
            return false;
        }
        uint64_t q = (uint64_t)cpu->r[base->reg] |
                     ((uint64_t)cpu->r[(base->reg + 1u) & 15u] << 32);
        q = (q & ~(mask << (uint32_t)pos)) | (((uint64_t)val & mask) << (uint32_t)pos);
        cpu->r[base->reg] = (uint32_t)(q & 0xFFFFFFFFu);
        if ((uint32_t)pos + size > 32u) {
            cpu->r[(base->reg + 1u) & 15u] = (uint32_t)(q >> 32);
        }
        return true;
    }
    int32_t byte_off = (pos >= 0) ? (pos >> 3) : -(((-pos) + 7) >> 3);
    uint32_t bit_off = (uint32_t)(pos - (byte_off << 3));
    uint32_t addr = base->addr + (uint32_t)byte_off;
    uint32_t nbytes = (bit_off + size + 7u) >> 3;
    uint64_t q = 0;
    for (uint32_t i = 0; i < nbytes; i++) {
        uint8_t b = vax_read8(cpu, addr + i);
        if (cpu->fault.active) return false;
        q |= (uint64_t)b << (i * 8u);
    }
    q = (q & ~(mask << bit_off)) | (((uint64_t)val & mask) << bit_off);
    for (uint32_t i = 0; i < nbytes; i++) {
        vax_write8(cpu, addr + i, (uint8_t)((q >> (i * 8u)) & 0xFFu));
        if (cpu->fault.active) return false;
    }
    return true;
}

/* =========================================================================
 * Integer Arithmetic Helpers (8, 16, 32-bit)
 * ========================================================================= */
static uint32_t do_add(vax_cpu_t *cpu, uint32_t a, uint32_t b, uint32_t cin, int bits) {
    uint64_t mask = (bits == 32) ? 0xFFFFFFFFull : ((1ull << bits) - 1ull);
    uint32_t sbit = 1u << (bits - 1);
    uint64_t sum = ((uint64_t)a & mask) + ((uint64_t)b & mask) + (uint64_t)cin;
    uint32_t res = (uint32_t)(sum & mask);
    uint32_t cc = 0;
    if (res == 0) cc |= PSL_Z;
    if (res & sbit) cc |= PSL_N;
    if (sum > mask) cc |= PSL_C;
    if ((~(a ^ b) & (a ^ res)) & sbit) cc |= PSL_V;
    set_cc_full(cpu, cc);
    check_iv_trap(cpu);
    return res;
}

/* VAX SUB computes dst - src - cin (C = borrow) */
static uint32_t do_sub(vax_cpu_t *cpu, uint32_t dst, uint32_t src, uint32_t cin, int bits) {
    uint64_t mask = (bits == 32) ? 0xFFFFFFFFull : ((1ull << bits) - 1ull);
    uint32_t sbit = 1u << (bits - 1);
    uint64_t ua = (uint64_t)dst & mask;
    uint64_t ub = (uint64_t)src & mask;
    uint64_t diff = ua - ub - (uint64_t)cin;
    uint32_t res = (uint32_t)(diff & mask);
    uint32_t cc = 0;
    if (res == 0) cc |= PSL_Z;
    if (res & sbit) cc |= PSL_N;
    if (ua < ub + (uint64_t)cin) cc |= PSL_C; /* Borrow */
    if (((dst ^ src) & (dst ^ res)) & sbit) cc |= PSL_V;
    set_cc_full(cpu, cc);
    check_iv_trap(cpu);
    return res;
}

static void do_cmp(vax_cpu_t *cpu, uint32_t src1, uint32_t src2, int bits) {
    uint32_t mask = (bits == 32) ? 0xFFFFFFFFu : ((1u << bits) - 1u);
    uint32_t u1 = src1 & mask, u2 = src2 & mask;
    int32_t s1 = (bits == 8) ? (int32_t)(int8_t)u1 :
                 (bits == 16) ? (int32_t)(int16_t)u1 : (int32_t)u1;
    int32_t s2 = (bits == 8) ? (int32_t)(int8_t)u2 :
                 (bits == 16) ? (int32_t)(int16_t)u2 : (int32_t)u2;
    uint32_t cc = 0;
    if (s1 < s2) cc |= PSL_N;
    if (u1 == u2) cc |= PSL_Z;
    if (u1 < u2) cc |= PSL_C;
    set_cc_full(cpu, cc);
}

static uint32_t do_mul(vax_cpu_t *cpu, int32_t a, int32_t b, int bits) {
    int64_t prod = (int64_t)a * (int64_t)b;
    int64_t minv = -(1ll << (bits - 1));
    int64_t maxv =  (1ll << (bits - 1)) - 1ll;
    uint32_t mask = (bits == 32) ? 0xFFFFFFFFu : ((1u << bits) - 1u);
    uint32_t sbit = 1u << (bits - 1);
    uint32_t res = (uint32_t)((uint64_t)prod & mask);
    uint32_t cc = 0;
    if (res == 0) cc |= PSL_Z;
    if (res & sbit) cc |= PSL_N;
    if (prod < minv || prod > maxv) cc |= PSL_V;
    set_cc_full(cpu, cc);
    check_iv_trap(cpu);
    return res;
}

static bool do_div(vax_cpu_t *cpu, int32_t divisor, int32_t dividend, int bits, uint32_t *out_q) {
    if (divisor == 0) {
        set_cc_full(cpu, PSL_V);
        vax_raise_fault(cpu, SCB_ARITH, 1, ARITH_INTDIV, 0, true);
        *out_q = 0;
        return false;
    }
    int32_t minv = (int32_t)(-(1ll << (bits - 1)));
    uint32_t mask = (bits == 32) ? 0xFFFFFFFFu : ((1u << bits) - 1u);
    uint32_t sbit = 1u << (bits - 1);
    if (dividend == minv && divisor == -1) {
        uint32_t res = (uint32_t)dividend & mask;
        uint32_t cc = PSL_V | ((res & sbit) ? PSL_N : 0u);
        set_cc_full(cpu, cc);
        check_iv_trap(cpu);
        *out_q = res;
        return true;
    }
    int32_t q = dividend / divisor;
    uint32_t res = (uint32_t)q & mask;
    uint32_t cc = 0;
    if (res == 0) cc |= PSL_Z;
    if (res & sbit) cc |= PSL_N;
    set_cc_full(cpu, cc);
    *out_q = res;
    return true;
}

/* =========================================================================
 * Procedure Call (CALLG / CALLS / RET)
 * ========================================================================= */
static void exec_call(vax_cpu_t *cpu, bool is_calls, uint32_t arg_or_num, uint32_t dst_addr) {
    uint16_t mask = vax_read16(cpu, dst_addr);
    if (cpu->fault.active) return;
    if (mask & 0x3000u) {
        /* Bits 13:12 MBZ */
        vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
        return;
    }

    uint32_t sp = cpu->r[VAX_SP];
    uint32_t tmp_ap;
    if (is_calls) {
        sp -= 4u;
        vax_write32(cpu, sp, arg_or_num);
        if (cpu->fault.active) return;
        tmp_ap = sp;
    } else {
        tmp_ap = arg_or_num;
    }

    uint32_t align = sp & 3u;
    sp &= ~3u;

    /* Count saved registers + 5 fixed frame longwords and probe bottom of stack */
    uint32_t reg_cnt = 0;
    for (int i = 0; i < 12; i++) {
        if (mask & (1u << i)) reg_cnt++;
    }
    uint32_t new_sp = sp - (reg_cnt + 5u) * 4u;
    /* Probe destination stack bottom before mutating */
    uint32_t pa_dummy;
    if (!vax_mmu_translate(cpu, new_sp, (int)PSL_GET_CUR(cpu->psl), VAX_ACC_WRITE, &pa_dummy, NULL)) {
        return;
    }

    /* Push R11 down to R0 */
    for (int i = 11; i >= 0; i--) {
        if (mask & (1u << i)) {
            sp -= 4u;
            vax_write32(cpu, sp, cpu->r[i]);
            if (cpu->fault.active) return;
        }
    }

    /* Push PC, FP, AP, FrameWord, 0 (Condition Handler) */
    uint32_t frame_word = (align << 30) |
                          (is_calls ? (1u << 29) : 0u) |
                          ((uint32_t)(mask & 0x0FFFu) << 16) |
                          (cpu->psl & 0xFFF0u);

    sp -= 4u; vax_write32(cpu, sp, cpu->r[VAX_PC]); if (cpu->fault.active) return;
    sp -= 4u; vax_write32(cpu, sp, cpu->r[VAX_FP]); if (cpu->fault.active) return;
    sp -= 4u; vax_write32(cpu, sp, cpu->r[VAX_AP]); if (cpu->fault.active) return;
    sp -= 4u; vax_write32(cpu, sp, frame_word);     if (cpu->fault.active) return;
    sp -= 4u; vax_write32(cpu, sp, 0u);             if (cpu->fault.active) return;

    cpu->r[VAX_SP] = sp;
    cpu->r[VAX_FP] = sp;
    cpu->r[VAX_AP] = tmp_ap;
    cpu->r[VAX_PC] = dst_addr + 2u;

    /* Update PSW: clear N,Z,V,C,FU; set IV/DV from mask bits 14/15; keep T */
    cpu->psl = (cpu->psl & ~(PSL_CC_MASK | PSL_IV | PSL_FU | PSL_DV)) |
               ((mask & 0x4000u) ? PSL_IV : 0u) |
               ((mask & 0x8000u) ? PSL_DV : 0u);
}

static void exec_ret(vax_cpu_t *cpu) {
    uint32_t sp = cpu->r[VAX_FP] + 4u;
    uint32_t frame_word = vax_read32(cpu, sp); if (cpu->fault.active) return; sp += 4u;
    uint32_t new_ap     = vax_read32(cpu, sp); if (cpu->fault.active) return; sp += 4u;
    uint32_t new_fp     = vax_read32(cpu, sp); if (cpu->fault.active) return; sp += 4u;
    uint32_t new_pc     = vax_read32(cpu, sp); if (cpu->fault.active) return; sp += 4u;

    if ((frame_word & 0x1000FF00u) != 0) {
        /* Bit 28 or PSW<15:8> must be zero */
        vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
        return;
    }

    uint32_t saved_r[12];
    uint32_t rmask = (frame_word >> 16) & 0x0FFFu;
    for (int i = 0; i < 12; i++) {
        if (rmask & (1u << i)) {
            saved_r[i] = vax_read32(cpu, sp);
            if (cpu->fault.active) return;
            sp += 4u;
        }
    }

    sp += (frame_word >> 30) & 3u;
    if (frame_word & (1u << 29)) {
        uint32_t numarg = vax_read32(cpu, sp);
        if (cpu->fault.active) return;
        sp += 4u + (numarg & 0xFFu) * 4u;
    }

    for (int i = 0; i < 12; i++) {
        if (rmask & (1u << i)) cpu->r[i] = saved_r[i];
    }
    cpu->r[VAX_SP] = sp;
    cpu->r[VAX_AP] = new_ap;
    cpu->r[VAX_FP] = new_fp;
    cpu->r[VAX_PC] = new_pc;
    cpu->psl = (cpu->psl & 0xFFFF0000u) | (frame_word & 0x000000FFu);
}

/* =========================================================================
 * REI / CHMx / LDPCTX / SVPCTX
 * ========================================================================= */
static void exec_rei(vax_cpu_t *cpu) {
    uint32_t sp = cpu->r[VAX_SP];
    uint32_t new_pc  = vax_read32(cpu, sp);      if (cpu->fault.active) return;
    uint32_t new_psl = vax_read32(cpu, sp + 4u); if (cpu->fault.active) return;

    uint32_t old_mode = PSL_GET_CUR(cpu->psl);
    uint32_t old_ipl  = PSL_GET_IPL(cpu->psl);
    bool old_is       = (cpu->psl & PSL_IS) != 0;

    uint32_t new_mode = PSL_GET_CUR(new_psl);
    uint32_t new_prv  = PSL_GET_PRV(new_psl);
    uint32_t new_ipl  = PSL_GET_IPL(new_psl);
    bool new_is       = (new_psl & PSL_IS) != 0;

    /* Strict VAX SRM PSL validation */
    if ((new_psl & PSL_MBZ) != 0 ||
        new_mode < old_mode ||
        (new_is && !old_is) ||
        (new_is && new_mode != VAX_MODE_K) ||
        (new_is && new_ipl == 0) ||
        (new_mode != VAX_MODE_K && new_ipl != 0) ||
        new_prv < new_mode ||
        new_ipl > old_ipl) {
        vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
        return;
    }

    cpu->r[VAX_SP] = sp + 8u;
    set_mode_is(cpu, new_mode, new_is);
    /* Preserve TP if T was set? Per VAX SRM: new_psl TP is loaded directly,
     * and if old_psl had TP, new_psl |= PSL_TP! */
    if (cpu->psl & PSL_TP) new_psl |= PSL_TP;
    cpu->psl = new_psl;
    cpu->r[VAX_PC] = new_pc;

    /* Check AST delivery */
    if (!new_is && new_mode >= cpu->astlvl) {
        cpu->sisr |= (1u << 2); /* IPL 2 AST software interrupt */
    }
    vax_eval_int(cpu);
}

static void exec_chm(vax_cpu_t *cpu, uint32_t target_mode, int32_t code) {
    if (cpu->psl & PSL_IS) {
        cpu->stop_reason = VAX_STOP_CHM_IS;
        cpu->halt_pc = cpu->inst_pc;
        return;
    }
    uint32_t old_psl = cpu->psl;
    uint32_t old_mode = PSL_GET_CUR(old_psl);
    uint32_t new_mode = (target_mode < old_mode) ? target_mode : old_mode;

    uint32_t scb_pa = (cpu->scbb & ~0x1FFu) + SCB_CHMK + new_mode * 4u;
    uint32_t vec = vax_phys_read32(cpu->bus, scb_pa);
    uint32_t new_pc = vec & ~3u;

    /* Target stack pointer */
    uint32_t tgt_sp = (new_mode == old_mode) ? cpu->r[VAX_SP] : cpu->stk[new_mode];

    /* Push PSL, PC, sign-extended code onto target mode stack */
    vax_write32_mode(cpu, tgt_sp - 4u,  old_psl & ~PSL_TP, (int)new_mode);
    if (cpu->fault.active) return;
    vax_write32_mode(cpu, tgt_sp - 8u,  cpu->r[VAX_PC],    (int)new_mode);
    if (cpu->fault.active) return;
    vax_write32_mode(cpu, tgt_sp - 12u, (uint32_t)code,    (int)new_mode);
    if (cpu->fault.active) return;

    set_mode_is(cpu, new_mode, false);
    cpu->r[VAX_SP] = tgt_sp - 12u;
    cpu->r[VAX_PC] = new_pc;
    cpu->psl = (new_mode << PSL_CUR_SHIFT) |
               (old_mode << PSL_PRV_SHIFT) |
               (old_psl & PSL_IPL_MASK);
    if (cpu->dbg) {
        vax_dbg_on_exc(cpu->dbg, SCB_CHMK + new_mode * 4u, cpu->inst_pc,
                       1, (uint32_t)code, 0, true);
    }
}

static void exec_svpctx(vax_cpu_t *cpu) {
    if (PSL_GET_CUR(cpu->psl) != VAX_MODE_K) {
        vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
        return;
    }
    uint32_t sp = cpu->r[VAX_SP];
    uint32_t save_pc  = vax_read32_mode(cpu, sp,      VAX_MODE_K); if (cpu->fault.active) return;
    uint32_t save_psl = vax_read32_mode(cpu, sp + 4u, VAX_MODE_K); if (cpu->fault.active) return;

    cpu->r[VAX_SP] = sp + 8u;
    uint32_t ksp;
    if (!(cpu->psl & PSL_IS)) {
        ksp = cpu->r[VAX_SP];
        cpu->stk[VAX_STK_KSP] = ksp;
        cpu->r[VAX_SP] = cpu->stk[VAX_STK_ISP];
        cpu->psl |= PSL_IS;
    } else {
        ksp = cpu->stk[VAX_STK_KSP];
    }

    uint32_t pa = cpu->pcbb;
    vax_phys_write32(cpu->bus, pa + 0x00u, ksp);
    vax_phys_write32(cpu->bus, pa + 0x04u, cpu->stk[VAX_STK_ESP]);
    vax_phys_write32(cpu->bus, pa + 0x08u, cpu->stk[VAX_STK_SSP]);
    vax_phys_write32(cpu->bus, pa + 0x0Cu, cpu->stk[VAX_STK_USP]);
    for (int i = 0; i < 14; i++) {
        vax_phys_write32(cpu->bus, pa + 0x10u + (uint32_t)i * 4u, cpu->r[i]);
    }
    vax_phys_write32(cpu->bus, pa + 0x48u, save_pc);
    vax_phys_write32(cpu->bus, pa + 0x4Cu, save_psl);
}

static void exec_ldpctx(vax_cpu_t *cpu) {
    if (PSL_GET_CUR(cpu->psl) != VAX_MODE_K) {
        vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
        return;
    }
    uint32_t pa = cpu->pcbb;
    uint32_t ksp = vax_phys_read32(cpu->bus, pa + 0x00u);
    uint32_t esp = vax_phys_read32(cpu->bus, pa + 0x04u);
    uint32_t ssp = vax_phys_read32(cpu->bus, pa + 0x08u);
    uint32_t usp = vax_phys_read32(cpu->bus, pa + 0x0Cu);
    uint32_t nr[14];
    for (int i = 0; i < 14; i++) {
        nr[i] = vax_phys_read32(cpu->bus, pa + 0x10u + (uint32_t)i * 4u);
    }
    uint32_t new_pc  = vax_phys_read32(cpu->bus, pa + 0x48u);
    uint32_t new_psl = vax_phys_read32(cpu->bus, pa + 0x4Cu);
    uint32_t p0br    = vax_phys_read32(cpu->bus, pa + 0x50u);
    uint32_t p0lr_w  = vax_phys_read32(cpu->bus, pa + 0x54u);
    uint32_t p1br    = vax_phys_read32(cpu->bus, pa + 0x58u);
    uint32_t p1lr_w  = vax_phys_read32(cpu->bus, pa + 0x5Cu);

    uint32_t ast = (p0lr_w >> 24) & 7u;
    if (ast > 4u) {
        vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
        return;
    }

    if (cpu->psl & PSL_IS) {
        cpu->stk[VAX_STK_ISP] = cpu->r[VAX_SP];
        cpu->psl &= ~PSL_IS;
    }
    cpu->stk[VAX_STK_KSP] = ksp;
    cpu->stk[VAX_STK_ESP] = esp;
    cpu->stk[VAX_STK_SSP] = ssp;
    cpu->stk[VAX_STK_USP] = usp;
    for (int i = 0; i < 14; i++) cpu->r[i] = nr[i];

    cpu->p0br = p0br & 0xFFFFFFFCu;
    cpu->p0lr = p0lr_w & 0x003FFFFFu;
    cpu->astlvl = ast;
    cpu->p1br = p1br & 0xFFFFFFFCu;
    cpu->p1lr = p1lr_w & 0x003FFFFFu;
    cpu->pme  = (p1lr_w >> 31) & 1u;
    vax_tlb_invalidate_proc(cpu);

    /* Push new_PSL and new_PC onto new KSP for subsequent REI */
    ksp -= 4u; vax_write32_mode(cpu, ksp, new_psl, VAX_MODE_K);
    ksp -= 4u; vax_write32_mode(cpu, ksp, new_pc,  VAX_MODE_K);
    cpu->r[VAX_SP] = ksp;
}

/* =========================================================================
 * Floating Point Helper Dispatch (F / D / G)
 * ========================================================================= */
static const uint8_t k_fp_size[3] = { SZ_F, SZ_D, SZ_G };

static bool fp_resop(vax_cpu_t *cpu, vax_fp_fmt_t fmt, uint64_t raw) {
    bool r = (fmt == VAX_FP_G) ? vax_g_is_resop(raw) : vax_f_is_resop((uint32_t)raw);
    if (r) vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false);
    return r;
}

static bool fp_store(vax_cpu_t *cpu, vax_fp_fmt_t fmt, const vax_op_t *dst, vax_ufp_t v) {
    uint32_t cc;
    bool ovf, und;
    uint64_t raw = vax_fp_pack(fmt, v, &cc, &ovf, &und);
    if (ovf) {
        vax_raise_fault(cpu, SCB_ARITH, 1, ARITH_FLTOVF_F, 0, false);
        return false;
    }
    if (und && (cpu->psl & PSL_FU)) {
        vax_raise_fault(cpu, SCB_ARITH, 1, ARITH_FLTUND_F, 0, false);
        return false;
    }
    write_op(cpu, dst, k_fp_size[fmt], raw);
    if (cpu->fault.active) return false;
    set_cc_full(cpu, cc);
    return true;
}

/* Instructions 0x40..0x55 (F), 0x60..0x75 (D) and FD 0x40..0x55 (G); op is the offset 0x00..0x15 */
static void exec_fp(vax_cpu_t *cpu, uint8_t op, vax_fp_fmt_t fmt) {
    static const uint8_t k_int_size[4] = { SZ_B, SZ_W, SZ_L, SZ_L };
    const int sz = k_fp_size[fmt];
    vax_op_t a, b, c, d, e;

    if (op >= 0x0C && op <= 0x0E) { /* CVTBx/Wx/Lx */
        if (!decode_op(cpu, OP_R, k_int_size[op & 3u], &a) || !decode_op(cpu, OP_W, sz, &b)) return;
        int32_t sv = (op == 0x0C) ? (int32_t)(int8_t)a.val :
                     (op == 0x0D) ? (int32_t)(int16_t)a.val : (int32_t)a.val;
        fp_store(cpu, fmt, &b, vax_fp_from_int(sv));
        return;
    }

    if (!decode_op(cpu, OP_R, sz, &a)) return;
    vax_ufp_t va = vax_fp_unpack(fmt, a.val);

    switch (op) {
        case 0x00: case 0x01: /* ADDx2/3 */
        case 0x02: case 0x03: /* SUBx2/3 */
        case 0x04: case 0x05: /* MULx2/3 */
        case 0x06: case 0x07: /* DIVx2/3 */ {
            bool is3 = (op & 1u) != 0;
            if (!decode_op(cpu, is3 ? OP_R : OP_M, sz, &b)) return;
            if (is3 && !decode_op(cpu, OP_W, sz, &c)) return;
            if (fp_resop(cpu, fmt, a.val) || fp_resop(cpu, fmt, b.val)) return;
            vax_ufp_t vb = vax_fp_unpack(fmt, b.val);
            switch (op >> 1) {
                case 1: va.neg = !va.neg; /* fall through */
                case 0: vb = vax_fp_add(vb, va); break;
                case 2: vb = vax_fp_mul(vb, va, ~0ull); break;
                default:
                    if (va.m == 0u) {
                        vax_raise_fault(cpu, SCB_ARITH, 1, ARITH_FLTDIV_F, 0, false);
                        return;
                    }
                    vb = vax_fp_div(vb, va);
                    break;
            }
            fp_store(cpu, fmt, is3 ? &c : &b, vb);
            break;
        }
        case 0x08: case 0x09: case 0x0A: case 0x0B: { /* CVTxB/W/L/RxL */
            int isz = k_int_size[op & 3u];
            int bits = (op == 0x08) ? 8 : (op == 0x09) ? 16 : 32;
            if (!decode_op(cpu, OP_W, isz, &b)) return;
            if (fp_resop(cpu, fmt, a.val)) return;
            bool ovf;
            uint32_t res = (uint32_t)vax_fp_to_int(va, bits, op == 0x0B, &ovf);
            if (bits < 32) res &= (1u << bits) - 1u;
            write_op(cpu, &b, isz, (uint64_t)res);
            if (cpu->fault.active) return;
            set_cc_full(cpu, ((res == 0u) ? PSL_Z : 0u) | ((res >> (bits - 1)) ? PSL_N : 0u) |
                             (ovf ? PSL_V : 0u));
            check_iv_trap(cpu);
            break;
        }
        case 0x0F: { /* ACBx limit.rx, add.rx, index.mx, displ.bw */
            if (!decode_op(cpu, OP_R, sz, &b) || !decode_op(cpu, OP_M, sz, &c)) return;
            int32_t disp = (int32_t)(int16_t)fetch16(cpu);
            if (cpu->fault.active) return;
            if (fp_resop(cpu, fmt, a.val) || fp_resop(cpu, fmt, b.val) ||
                fp_resop(cpu, fmt, c.val)) return;
            vax_ufp_t add = vax_fp_unpack(fmt, b.val);
            vax_ufp_t idx = vax_fp_add(vax_fp_unpack(fmt, c.val), add);
            uint32_t saved_c = cpu->psl & PSL_C;
            if (!fp_store(cpu, fmt, &c, idx)) return;
            cpu->psl = (cpu->psl & ~PSL_C) | saved_c;
            uint32_t cc;
            bool ovf, und;
            idx = vax_fp_unpack(fmt, vax_fp_pack(fmt, idx, &cc, &ovf, &und)); /* Rounded index */
            int cmp = vax_fp_cmp(idx, va);
            if (add.neg ? (cmp >= 0) : (cmp <= 0)) cpu->r[VAX_PC] += (uint32_t)disp;
            break;
        }
        case 0x10: /* MOVx */
        case 0x12: /* MNEGx */ {
            if (!decode_op(cpu, OP_W, sz, &b)) return;
            if (fp_resop(cpu, fmt, a.val)) return;
            uint64_t raw = a.val;
            uint32_t cc = (op == 0x10) ? (cpu->psl & PSL_C) : 0u;
            if (op == 0x12) raw = (va.m == 0u) ? 0u : (raw ^ 0x8000u);
            write_op(cpu, &b, sz, raw);
            if (cpu->fault.active) return;
            set_cc_full(cpu, cc | ((va.m == 0u) ? PSL_Z : (raw & 0x8000u) ? PSL_N : 0u));
            break;
        }
        case 0x11: /* CMPx */
        case 0x13: /* TSTx */ {
            vax_ufp_t vb = { 0, 0, false };
            if (op == 0x11) {
                if (!decode_op(cpu, OP_R, sz, &b)) return;
                vb = vax_fp_unpack(fmt, b.val);
            }
            if (fp_resop(cpu, fmt, a.val)) return;
            if (op == 0x11 && fp_resop(cpu, fmt, b.val)) return;
            int cmp = vax_fp_cmp(va, vb);
            set_cc_full(cpu, (cmp == 0) ? PSL_Z : (cmp < 0) ? PSL_N : 0u);
            break;
        }
        case 0x14: { /* EMODx mulr.rx, mulrx.rb/rw, muld.rx, int.wl, fract.wx */
            if (!decode_op(cpu, OP_R, (fmt == VAX_FP_G) ? SZ_W : SZ_B, &b) ||
                !decode_op(cpu, OP_R, sz, &c) || !decode_op(cpu, OP_W, SZ_L, &d) ||
                !decode_op(cpu, OP_W, sz, &e)) return;
            if (fp_resop(cpu, fmt, a.val) || fp_resop(cpu, fmt, c.val)) return;
            uint64_t mask = ~0ull; /* Product fraction: 64 bits, 32 for F */
            if (va.m != 0u) {
                if (fmt == VAX_FP_G)      va.m |= (b.val & 0xFFFFu) >> 5;
                else if (fmt == VAX_FP_D) va.m |= b.val & 0xFFu;
                else                      va.m |= (b.val & 0xFFu) << 32;
            }
            if (fmt == VAX_FP_F) mask <<= 32;
            vax_ufp_t prod = vax_fp_mul(va, vax_fp_unpack(fmt, c.val), mask);
            bool ovf;
            uint32_t iv = (uint32_t)vax_fp_to_int(prod, 32, false, &ovf);
            write_op(cpu, &d, SZ_L, iv);
            if (cpu->fault.active) return;
            if (!fp_store(cpu, fmt, &e, vax_fp_fraction(prod))) return;
            if (ovf) { cpu->psl |= PSL_V; check_iv_trap(cpu); }
            break;
        }
        case 0x15: { /* POLYx arg.rx, degree.rw, tbladdr.ab */
            if (!decode_op(cpu, OP_R, SZ_W, &b) || !decode_op(cpu, OP_A, SZ_B, &c)) return;
            uint32_t deg = (uint32_t)(b.val & 0xFFFFu);
            uint32_t tbl = c.addr;
            uint32_t step = (fmt == VAX_FP_F) ? 4u : 8u;
            uint64_t mask = (fmt == VAX_FP_F) ? ~0ull << 33 : ~1ull; /* 31 or 63 bits */
            if (deg > 31u) { vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false); return; }
            if (fp_resop(cpu, fmt, a.val)) return;
            vax_ufp_t acc = { 0, 0, false };
            for (uint32_t i = 0; i <= deg; i++, tbl += step) {
                uint64_t cf = (fmt == VAX_FP_F) ? vax_read32(cpu, tbl) : vax_read64(cpu, tbl);
                if (cpu->fault.active || fp_resop(cpu, fmt, cf)) return;
                acc = vax_fp_add(vax_fp_mul(acc, va, mask), vax_fp_unpack(fmt, cf));
                uint32_t cc;
                bool ovf, und;
                uint64_t raw = vax_fp_pack(fmt, acc, &cc, &ovf, &und); /* Rounded at each step */
                if (ovf || (und && (cpu->psl & PSL_FU))) break;        /* fp_store raises it */
                acc = vax_fp_unpack(fmt, raw);
            }
            vax_op_t r0op = { .is_reg = true, .reg = VAX_R0 };
            if (!fp_store(cpu, fmt, &r0op, acc)) return;
            if (fmt == VAX_FP_F) cpu->r[VAX_R1] = 0;
            cpu->r[VAX_R2] = 0;
            cpu->r[VAX_R3] = tbl;
            if (fmt != VAX_FP_F) { cpu->r[VAX_R4] = 0; cpu->r[VAX_R5] = 0; }
            break;
        }
        default:
            vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
            break;
    }
}

/* CVTFD, CVTDF, CVTFG, CVTGF */
static void exec_fp_cvt(vax_cpu_t *cpu, vax_fp_fmt_t from, vax_fp_fmt_t to) {
    vax_op_t a, b;
    if (!decode_op(cpu, OP_R, k_fp_size[from], &a) || !decode_op(cpu, OP_W, k_fp_size[to], &b)) return;
    if (fp_resop(cpu, from, a.val)) return;
    fp_store(cpu, to, &b, vax_fp_unpack(from, a.val));
}

/* =========================================================================
 * Extended 0xFD Prefix (78132 G-float & BUGL)
 * ========================================================================= */
static void exec_fd_opcode(vax_cpu_t *cpu) {
    uint8_t op2 = fetch8(cpu);
    if (cpu->fault.active) return;
    vax_op_t a;

    switch (op2) {
        case 0x33: exec_fp_cvt(cpu, VAX_FP_G, VAX_FP_F); break; /* CVTGF */
        case 0x99: exec_fp_cvt(cpu, VAX_FP_F, VAX_FP_G); break; /* CVTFG */
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55:
            exec_fp(cpu, (uint8_t)(op2 - 0x40u), VAX_FP_G);
            break;
        case 0xFF: /* BUGL */
            if (!decode_op(cpu, OP_R, SZ_L, &a)) return;
            vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
            break;
        default:
            /* H-float & octaword are unimplemented on MicroVAX II -> RESOP */
            vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
            break;
    }
}

/* =========================================================================
 * Main Single-Instruction Execution
 * ========================================================================= */
/* 78032 halt codes, SAVPSL<13:8> */
#define HALT_EXTERNAL  0x02u /* Console BREAK */
#define HALT_POWER_UP  0x03u
#define HALT_KSNV      0x04u /* Interrupt stack not valid */
#define HALT_DBL_ERR   0x05u
#define HALT_INST      0x06u
#define HALT_SCB       0x07u
#define HALT_CHM_IS    0x0Au

/* The CPU saves its state and restarts at the ROM, which acts on the halt code */
static void enter_rom_console(vax_cpu_t *cpu, uint32_t code) {
    uint32_t idx = (cpu->psl & PSL_IS) ? VAX_STK_ISP : PSL_GET_CUR(cpu->psl);
    cpu->stk[idx] = cpu->r[VAX_SP];
    cpu->savisp = cpu->stk[VAX_STK_ISP];
    cpu->savpc  = cpu->r[VAX_PC];
    cpu->savpsl = (cpu->psl & 0xFFFF00FFu) | (code << 8) | (cpu->mapen ? 0x8000u : 0u);
    cpu->mapen = 0;
    cpu->prefetched = false;
    cpu->psl = PSL_IS | (31u << PSL_IPL_SHIFT);
    cpu->r[VAX_PC] = KA630_ROM_BASE;
    cpu->fault.active = false;
    if (cpu->bus) cpu->bus->nxm_fault = false;
    vax_tlb_invalidate_all(cpu);
    vax_eval_int(cpu);
}

void vax_cpu_boot_rom(vax_cpu_t *cpu) {
    vax_cpu_reset(cpu);
    enter_rom_console(cpu, HALT_POWER_UP);
    cpu->rom_console = true;
}

static vax_stop_reason_t step_inst(vax_cpu_t *cpu);

vax_stop_reason_t vax_cpu_step(vax_cpu_t *cpu) {
    bool prefetched = cpu->prefetched;
    vax_stop_reason_t st = step_inst(cpu);
    if (prefetched) {
        cpu->prefetched = false;
        cpu->mapen = cpu->mapen_next ? 1u : 0u;
        vax_tlb_invalidate_all(cpu);
    }
    if (st == VAX_STOP_NONE || !cpu->rom_console) return st;
    uint32_t code;
    switch (st) {
        case VAX_STOP_HALT:    code = HALT_INST;    break;
        case VAX_STOP_KSNV:    code = HALT_KSNV;    break;
        case VAX_STOP_DBL_ERR: code = HALT_DBL_ERR; break;
        case VAX_STOP_WCS_SCB: code = HALT_SCB;     break;
        case VAX_STOP_CHM_IS:  code = HALT_CHM_IS;  break;
        default:               return st;
    }
    enter_rom_console(cpu, code);
    cpu->stop_reason = VAX_STOP_NONE;
    return VAX_STOP_NONE;
}

static vax_stop_reason_t step_inst(vax_cpu_t *cpu) {
    if (cpu->stop_reason != VAX_STOP_NONE) {
        return cpu->stop_reason;
    }

    /* Console TX pacing */
    if (cpu->tx_delay > 0u) {
        if (--cpu->tx_delay == 0u) {
            cpu->txcs |= CON_CSR_DONE;
            if (cpu->txcs & CON_CSR_IE) cpu->tx_int_pending = true;
            vax_eval_int(cpu);
        }
    }

    /* Deferred Q-bus device interrupts (e.g., UQSSP init/completion pacing) */
    if (cpu->bus && cpu->bus->qdev_tick_active) {
        bool still_active = false;
        for (int i = 0; i < cpu->bus->qdev_count; i++) {
            if (cpu->bus->qdevs[i].tick && cpu->bus->qdevs[i].tick(cpu->bus->qdevs[i].ctx)) {
                still_active = true;
            }
        }
        cpu->bus->qdev_tick_active = still_active;
    }

    /* Interval clock divider (100 Hz cadence) + 1 Hz MC146818 RTC tick */
    if (++cpu->clock_div >= cpu->clock_period) {
        cpu->clock_div = 0u;
        if (cpu->iccs & ICCS_IE) {
            cpu->clock_pending = true;
            vax_eval_int(cpu);
        }
        if (++cpu->rtc_sub_ticks >= 100u) {
            cpu->rtc_sub_ticks = 0u;
            if (cpu->bus) vax_bus_rtc_tick(cpu->bus);
        }
    }

    /* Check pending hardware/software interrupts before instruction fetch */
    if (cpu->pending_ipl > PSL_GET_IPL(cpu->psl)) {
        if (!deliver_pending_interrupt(cpu)) {
            return cpu->stop_reason;
        }
    }

    /* Check Trace Pending (TP) fault before instruction fetch */
    if (cpu->psl & PSL_TP) {
        cpu->psl &= ~PSL_TP;
        if (!push_exc_frame(cpu, SCB_TP, false, 0, 0, 0, 0)) {
            return cpu->stop_reason;
        }
    }

    /* Prepare rollback state */
    cpu->inst_pc = cpu->r[VAX_PC];
    cpu->rb_count = 0;
    cpu->fault.active = false;
    if (cpu->bus) cpu->bus->nxm_fault = false;
    bool trace_arm = (cpu->psl & PSL_T) != 0;
    bool suppress_tp = false;

    if (cpu->dbg) cpu->dbg->wp_triggered = false;
    uint8_t op = fetch8(cpu);
    if (cpu->fault.active) {
        deliver_pending_fault(cpu);
        return cpu->stop_reason;
    }
    if (cpu->dbg && cpu->dbg->active) {
        vax_dbg_record_step(cpu->dbg, cpu->inst_pc, op, 0u);
    }

    vax_op_t o0, o1, o2, o3, o4, o5;

    switch (op) {
        /* -----------------------------------------------------------------
         * 0x00 .. 0x0F: System, Call/Ret, Probe, Queue
         * ----------------------------------------------------------------- */
        case 0x00: /* HALT */
            if (PSL_GET_CUR(cpu->psl) != VAX_MODE_K) {
                vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
            } else {
                cpu->savpc  = cpu->r[VAX_PC];
                cpu->savpsl = cpu->psl;
                cpu->savisp = (cpu->psl & PSL_IS) ? cpu->r[VAX_SP] : cpu->stk[VAX_STK_ISP];
                cpu->stop_reason = VAX_STOP_HALT;
                cpu->halt_pc = cpu->inst_pc;
            }
            break;

        case 0x01: /* NOP */
            break;

        case 0x02: /* REI */
            exec_rei(cpu);
            suppress_tp = true;
            break;

        case 0x03: /* BPT */
            vax_raise_fault(cpu, SCB_BPT, 0, 0, 0, false);
            suppress_tp = true;
            break;

        case 0x04: /* RET */
            exec_ret(cpu);
            break;

        case 0x05: { /* RSB */
            uint32_t new_pc = vax_read32(cpu, cpu->r[VAX_SP]);
            if (cpu->fault.active) break;
            cpu->r[VAX_SP] += 4u;
            cpu->r[VAX_PC] = new_pc;
            break;
        }

        case 0x06: /* LDPCTX */
            exec_ldpctx(cpu);
            break;

        case 0x07: /* SVPCTX */
            exec_svpctx(cpu);
            break;

        case 0x0A: { /* INDEX subscript.rl, low.rl, high.rl, size.rl, indexin.rl, indexout.wl */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1) ||
                !decode_op(cpu, OP_R, SZ_L, &o2) || !decode_op(cpu, OP_R, SZ_L, &o3) ||
                !decode_op(cpu, OP_R, SZ_L, &o4) || !decode_op(cpu, OP_W, SZ_L, &o5)) break;
            int32_t sub = (int32_t)o0.val;
            int32_t low = (int32_t)o1.val;
            int32_t hi  = (int32_t)o2.val;
            int32_t sz  = (int32_t)o3.val;
            int32_t in  = (int32_t)o4.val;
            int32_t res = (in + sub) * sz;
            write_op(cpu, &o5, SZ_L, (uint32_t)res);
            if (cpu->fault.active) break;
            set_cc_full(cpu, ((res == 0) ? PSL_Z : 0u) | ((res < 0) ? PSL_N : 0u));
            if (sub < low || sub > hi) {
                vax_raise_fault(cpu, SCB_ARITH, 1, ARITH_SUBRNG, 0, true);
            }
            break;
        }

        case 0x0B: { /* CRC tbl.ab, inicrc.rl, strlen.rw, stream.ab */
            if (!decode_op(cpu, OP_A, SZ_B, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1) ||
                !decode_op(cpu, OP_R, SZ_W, &o2) || !decode_op(cpu, OP_A, SZ_B, &o3)) break;
            uint32_t tbl = o0.addr;
            uint32_t crc = (uint32_t)o1.val;
            uint32_t len = (uint32_t)(o2.val & 0xFFFFu);
            uint32_t str = o3.addr;
            for (uint32_t i = 0; i < len; i++) {
                uint8_t b = vax_read8(cpu, str + i); if (cpu->fault.active) break;
                crc ^= (uint32_t)b;
                uint32_t t0 = vax_read32(cpu, tbl + (crc & 0x0Fu) * 4u); if (cpu->fault.active) break;
                crc = (crc >> 4) ^ t0;
                uint32_t t1 = vax_read32(cpu, tbl + (crc & 0x0Fu) * 4u); if (cpu->fault.active) break;
                crc = (crc >> 4) ^ t1;
            }
            if (cpu->fault.active) break;
            cpu->r[VAX_R0] = crc;
            cpu->r[VAX_R1] = 0;
            cpu->r[VAX_R2] = 0;
            cpu->r[VAX_R3] = str + len;
            set_cc_nz(cpu, crc, 0x80000000u);
            break;
        }

        case 0x0C: /* PROBER mode.rb, len.rw, base.ab */
        case 0x0D: /* PROBEW mode.rb, len.rw, base.ab */ {
            if (!decode_op(cpu, OP_R, SZ_B, &o0) ||
                !decode_op(cpu, OP_R, SZ_W, &o1) ||
                !decode_op(cpu, OP_A, SZ_B, &o2)) break;
            int cur = (int)PSL_GET_CUR(cpu->psl);
            int pmode = (int)(o0.val & 3u);
            if (cur > pmode) pmode = cur; /* Less privileged (larger number) wins */
            int acc = (op == 0x0D) ? VAX_ACC_WRITE : VAX_ACC_READ;
            uint32_t base_va = o2.addr;
            uint32_t len = (uint32_t)(o1.val & 0xFFFFu);
            bool ok = vax_mmu_probe(cpu, base_va, pmode, acc);
            if (ok && len > 0u) {
                ok = vax_mmu_probe(cpu, base_va + len - 1u, pmode, acc);
            }
            /* Z = 0 if accessible, Z = 1 if NOT accessible! N=0, V=0, C preserved */
            uint32_t cc = (cpu->psl & PSL_C) | (ok ? 0u : PSL_Z);
            set_cc_full(cpu, cc);
            break;
        }

        case 0x0E: { /* INSQUE entry.ab, pred.ab */
            if (!decode_op(cpu, OP_A, SZ_B, &o0) || !decode_op(cpu, OP_A, SZ_B, &o1)) break;
            uint32_t entry = o0.addr;
            uint32_t pred  = o1.addr;
            uint32_t succ  = vax_read32(cpu, pred); if (cpu->fault.active) break;
            /* Write entry->flink=succ, entry->blink=pred, succ->blink=entry, pred->flink=entry */
            vax_write32(cpu, entry,      succ);  if (cpu->fault.active) break;
            vax_write32(cpu, entry + 4u, pred);  if (cpu->fault.active) break;
            vax_write32(cpu, succ + 4u,  entry); if (cpu->fault.active) break;
            vax_write32(cpu, pred,       entry); if (cpu->fault.active) break;
            do_cmp(cpu, succ, pred, 32); /* Z=1 if queue was empty (succ==pred) */
            break;
        }

        case 0x0F: { /* REMQUE entry.ab, addr.wl */
            if (!decode_op(cpu, OP_A, SZ_B, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            uint32_t entry = o0.addr;
            uint32_t succ  = vax_read32(cpu, entry);      if (cpu->fault.active) break;
            uint32_t pred  = vax_read32(cpu, entry + 4u); if (cpu->fault.active) break;
            write_op(cpu, &o1, SZ_L, entry);              if (cpu->fault.active) break;
            if (succ == entry) {
                /* Queue was empty: V=1, Z=1, N=0, C=0 */
                set_cc_full(cpu, PSL_V | PSL_Z);
            } else {
                vax_write32(cpu, pred,      succ); if (cpu->fault.active) break;
                vax_write32(cpu, succ + 4u, pred); if (cpu->fault.active) break;
                do_cmp(cpu, succ, pred, 32); /* Z=1 if queue is now empty */
            }
            break;
        }

        /* -----------------------------------------------------------------
         * 0x10 .. 0x1F: Branches, BSBB, JSB, JMP
         * ----------------------------------------------------------------- */
        case 0x10: { /* BSBB displ.bb */
            int32_t d = (int32_t)(int8_t)fetch8(cpu);
            if (cpu->fault.active) break;
            vax_write32(cpu, cpu->r[VAX_SP] - 4u, cpu->r[VAX_PC]);
            if (cpu->fault.active) break;
            cpu->r[VAX_SP] -= 4u;
            cpu->r[VAX_PC] += (uint32_t)d;
            break;
        }
        case 0x11: { /* BRB displ.bb */
            int32_t d = (int32_t)(int8_t)fetch8(cpu);
            if (cpu->fault.active) break;
            cpu->r[VAX_PC] += (uint32_t)d;
            break;
        }
        case 0x12: case 0x13: case 0x14: case 0x15:
        case 0x18: case 0x19: case 0x1A: case 0x1B:
        case 0x1C: case 0x1D: case 0x1E: case 0x1F: {
            int32_t d = (int32_t)(int8_t)fetch8(cpu);
            if (cpu->fault.active) break;
            uint32_t p = cpu->psl;
            bool take = false;
            switch (op) {
                case 0x12: take = !(p & PSL_Z); break;                  /* BNEQ / BNEQU */
                case 0x13: take =  (p & PSL_Z) != 0; break;             /* BEQL / BEQLU */
                case 0x14: take = !(p & (PSL_N | PSL_Z)); break;        /* BGTR */
                case 0x15: take =  (p & (PSL_N | PSL_Z)) != 0; break;   /* BLEQ */
                case 0x18: take = !(p & PSL_N); break;                  /* BGEQ */
                case 0x19: take =  (p & PSL_N) != 0; break;             /* BLSS */
                case 0x1A: take = !(p & (PSL_C | PSL_Z)); break;        /* BGTRU */
                case 0x1B: take =  (p & (PSL_C | PSL_Z)) != 0; break;   /* BLEQU */
                case 0x1C: take = !(p & PSL_V); break;                  /* BVC */
                case 0x1D: take =  (p & PSL_V) != 0; break;             /* BVS */
                case 0x1E: take = !(p & PSL_C); break;                  /* BGEQU / BCC */
                case 0x1F: take =  (p & PSL_C) != 0; break;             /* BLSSU / BCS */
            }
            if (take) cpu->r[VAX_PC] += (uint32_t)d;
            break;
        }
        case 0x16: { /* JSB dst.ab */
            if (!decode_op(cpu, OP_A, SZ_B, &o0)) break;
            vax_write32(cpu, cpu->r[VAX_SP] - 4u, cpu->r[VAX_PC]);
            if (cpu->fault.active) break;
            cpu->r[VAX_SP] -= 4u;
            cpu->r[VAX_PC] = o0.addr;
            break;
        }
        case 0x17: { /* JMP dst.ab */
            if (!decode_op(cpu, OP_A, SZ_B, &o0)) break;
            cpu->r[VAX_PC] = o0.addr;
            break;
        }

        /* -----------------------------------------------------------------
         * 0x28 .. 0x3F: Character Strings, BSBW, BRW, Word Conv & ACBW
         * ----------------------------------------------------------------- */
        case 0x28: { /* MOVC3 len.rw, srcaddr.ab, dstaddr.ab */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) ||
                !decode_op(cpu, OP_A, SZ_B, &o1) ||
                !decode_op(cpu, OP_A, SZ_B, &o2)) break;
            uint32_t len = (uint32_t)(o0.val & 0xFFFFu);
            uint32_t src = o1.addr;
            uint32_t dst = o2.addr;
            /* Handle overlapping regions per VAX SRM */
            if (dst > src && dst < src + len) {
                for (uint32_t i = len; i > 0u; i--) {
                    uint8_t b = vax_read8(cpu, src + i - 1u);
                    if (cpu->fault.active) break;
                    vax_write8(cpu, dst + i - 1u, b);
                    if (cpu->fault.active) break;
                }
            } else {
                for (uint32_t i = 0; i < len; i++) {
                    uint8_t b = vax_read8(cpu, src + i);
                    if (cpu->fault.active) break;
                    vax_write8(cpu, dst + i, b);
                    if (cpu->fault.active) break;
                }
            }
            if (cpu->fault.active) break;
            cpu->r[VAX_R0] = 0;
            cpu->r[VAX_R1] = src + len;
            cpu->r[VAX_R2] = 0;
            cpu->r[VAX_R3] = dst + len;
            cpu->r[VAX_R4] = 0;
            cpu->r[VAX_R5] = 0;
            set_cc_full(cpu, PSL_Z);
            break;
        }

        case 0x29: { /* CMPC3 len.rw, src1addr.ab, src2addr.ab */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) ||
                !decode_op(cpu, OP_A, SZ_B, &o1) ||
                !decode_op(cpu, OP_A, SZ_B, &o2)) break;
            uint32_t len = (uint32_t)(o0.val & 0xFFFFu);
            uint32_t s1 = o1.addr, s2 = o2.addr;
            uint8_t b1 = 0, b2 = 0;
            while (len > 0u) {
                b1 = vax_read8(cpu, s1); if (cpu->fault.active) break;
                b2 = vax_read8(cpu, s2); if (cpu->fault.active) break;
                if (b1 != b2) break;
                s1++; s2++; len--;
            }
            if (cpu->fault.active) break;
            cpu->r[VAX_R0] = len;
            cpu->r[VAX_R1] = s1;
            cpu->r[VAX_R2] = len;
            cpu->r[VAX_R3] = s2;
            if (len == 0u) set_cc_full(cpu, PSL_Z);
            else do_cmp(cpu, b1, b2, 8);
            break;
        }

        case 0x2A: /* SCANC len.rw, addr.ab, tbladdr.ab, mask.rb */
        case 0x2B: /* SPANC len.rw, addr.ab, tbladdr.ab, mask.rb */ {
            if (!decode_op(cpu, OP_R, SZ_W, &o0) ||
                !decode_op(cpu, OP_A, SZ_B, &o1) ||
                !decode_op(cpu, OP_A, SZ_B, &o2) ||
                !decode_op(cpu, OP_R, SZ_B, &o3)) break;
            uint32_t len = (uint32_t)(o0.val & 0xFFFFu);
            uint32_t addr = o1.addr;
            uint32_t tbl  = o2.addr;
            uint8_t mask  = (uint8_t)o3.val;
            bool is_scan = (op == 0x2A);
            while (len > 0u) {
                uint8_t ch = vax_read8(cpu, addr); if (cpu->fault.active) break;
                uint8_t tv = vax_read8(cpu, tbl + ch); if (cpu->fault.active) break;
                bool hit = ((tv & mask) != 0);
                if (is_scan ? hit : !hit) break;
                addr++; len--;
            }
            if (cpu->fault.active) break;
            cpu->r[VAX_R0] = len;
            cpu->r[VAX_R1] = addr;
            cpu->r[VAX_R2] = 0;
            cpu->r[VAX_R3] = tbl;
            set_cc_full(cpu, (len == 0u) ? PSL_Z : 0u);
            break;
        }

        case 0x2C: { /* MOVC5 srclen.rw, srcaddr.ab, fill.rb, dstlen.rw, dstaddr.ab */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) ||
                !decode_op(cpu, OP_A, SZ_B, &o1) ||
                !decode_op(cpu, OP_R, SZ_B, &o2) ||
                !decode_op(cpu, OP_R, SZ_W, &o3) ||
                !decode_op(cpu, OP_A, SZ_B, &o4)) break;
            uint32_t slen = (uint32_t)(o0.val & 0xFFFFu);
            uint32_t src  = o1.addr;
            uint8_t  fill = (uint8_t)o2.val;
            uint32_t dlen = (uint32_t)(o3.val & 0xFFFFu);
            uint32_t dst  = o4.addr;
            uint32_t clen = (slen < dlen) ? slen : dlen;

            if (dst > src && dst < src + clen) {
                for (uint32_t i = clen; i > 0u; i--) {
                    uint8_t b = vax_read8(cpu, src + i - 1u); if (cpu->fault.active) break;
                    vax_write8(cpu, dst + i - 1u, b);         if (cpu->fault.active) break;
                }
            } else {
                for (uint32_t i = 0; i < clen; i++) {
                    uint8_t b = vax_read8(cpu, src + i); if (cpu->fault.active) break;
                    vax_write8(cpu, dst + i, b);         if (cpu->fault.active) break;
                }
            }
            if (cpu->fault.active) break;
            for (uint32_t i = clen; i < dlen; i++) {
                vax_write8(cpu, dst + i, fill);
                if (cpu->fault.active) break;
            }
            if (cpu->fault.active) break;
            cpu->r[VAX_R0] = (slen > dlen) ? (slen - dlen) : 0u;
            cpu->r[VAX_R1] = src + clen;
            cpu->r[VAX_R2] = 0;
            cpu->r[VAX_R3] = dst + dlen;
            cpu->r[VAX_R4] = 0;
            cpu->r[VAX_R5] = 0;
            do_cmp(cpu, slen, dlen, 16);
            break;
        }

        case 0x2D: { /* CMPC5 s1len.rw, s1addr.ab, fill.rb, s2len.rw, s2addr.ab */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) ||
                !decode_op(cpu, OP_A, SZ_B, &o1) ||
                !decode_op(cpu, OP_R, SZ_B, &o2) ||
                !decode_op(cpu, OP_R, SZ_W, &o3) ||
                !decode_op(cpu, OP_A, SZ_B, &o4)) break;
            uint32_t l1 = (uint32_t)(o0.val & 0xFFFFu);
            uint32_t s1 = o1.addr;
            uint8_t fill = (uint8_t)o2.val;
            uint32_t l2 = (uint32_t)(o3.val & 0xFFFFu);
            uint32_t s2 = o4.addr;
            uint8_t b1 = 0, b2 = 0;
            bool diff = false;
            while (l1 > 0u || l2 > 0u) {
                b1 = (l1 > 0u) ? vax_read8(cpu, s1) : fill;
                if (cpu->fault.active) break;
                b2 = (l2 > 0u) ? vax_read8(cpu, s2) : fill;
                if (cpu->fault.active) break;
                if (b1 != b2) { diff = true; break; }
                if (l1 > 0u) { s1++; l1--; }
                if (l2 > 0u) { s2++; l2--; }
            }
            if (cpu->fault.active) break;
            cpu->r[VAX_R0] = l1;
            cpu->r[VAX_R1] = s1;
            cpu->r[VAX_R2] = l2;
            cpu->r[VAX_R3] = s2;
            if (!diff) set_cc_full(cpu, PSL_Z);
            else do_cmp(cpu, b1, b2, 8);
            break;
        }

        case 0x2E: { /* MOVTC srclen.rw, src.ab, fill.rb, tbl.ab, dstlen.rw, dst.ab */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_A, SZ_B, &o1) ||
                !decode_op(cpu, OP_R, SZ_B, &o2) || !decode_op(cpu, OP_A, SZ_B, &o3) ||
                !decode_op(cpu, OP_R, SZ_W, &o4) || !decode_op(cpu, OP_A, SZ_B, &o5)) break;
            uint32_t slen = (uint32_t)(o0.val & 0xFFFFu);
            uint32_t src  = o1.addr;
            uint8_t  fill = (uint8_t)o2.val;
            uint32_t tbl  = o3.addr;
            uint32_t dlen = (uint32_t)(o4.val & 0xFFFFu);
            uint32_t dst  = o5.addr;
            uint32_t clen = (slen < dlen) ? slen : dlen;
            for (uint32_t i = 0; i < clen; i++) {
                uint8_t ch = vax_read8(cpu, src + i); if (cpu->fault.active) break;
                uint8_t tr = vax_read8(cpu, tbl + ch); if (cpu->fault.active) break;
                vax_write8(cpu, dst + i, tr);          if (cpu->fault.active) break;
            }
            if (cpu->fault.active) break;
            for (uint32_t i = clen; i < dlen; i++) {
                vax_write8(cpu, dst + i, fill);
                if (cpu->fault.active) break;
            }
            if (cpu->fault.active) break;
            cpu->r[VAX_R0] = (slen > dlen) ? (slen - dlen) : 0u;
            cpu->r[VAX_R1] = src + clen;
            cpu->r[VAX_R2] = 0;
            cpu->r[VAX_R3] = tbl;
            cpu->r[VAX_R4] = 0;
            cpu->r[VAX_R5] = dst + dlen;
            do_cmp(cpu, slen, dlen, 16);
            break;
        }

        case 0x2F: { /* MOVTUC srclen.rw, src.ab, esc.rb, tbl.ab, dstlen.rw, dst.ab */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_A, SZ_B, &o1) ||
                !decode_op(cpu, OP_R, SZ_B, &o2) || !decode_op(cpu, OP_A, SZ_B, &o3) ||
                !decode_op(cpu, OP_R, SZ_W, &o4) || !decode_op(cpu, OP_A, SZ_B, &o5)) break;
            uint32_t slen = (uint32_t)(o0.val & 0xFFFFu);
            uint32_t src  = o1.addr;
            uint8_t  esc  = (uint8_t)o2.val;
            uint32_t tbl  = o3.addr;
            uint32_t dlen = (uint32_t)(o4.val & 0xFFFFu);
            uint32_t dst  = o5.addr;
            uint32_t srem = slen, drem = dlen;
            bool stopped = false;
            while (srem > 0u && drem > 0u) {
                uint8_t ch = vax_read8(cpu, src); if (cpu->fault.active) break;
                uint8_t tr = vax_read8(cpu, tbl + ch); if (cpu->fault.active) break;
                if (tr == esc) { stopped = true; break; }
                vax_write8(cpu, dst, tr); if (cpu->fault.active) break;
                src++; dst++; srem--; drem--;
            }
            if (cpu->fault.active) break;
            cpu->r[VAX_R0] = srem;
            cpu->r[VAX_R1] = src;
            cpu->r[VAX_R2] = 0;
            cpu->r[VAX_R3] = tbl;
            cpu->r[VAX_R4] = drem;
            cpu->r[VAX_R5] = dst;
            do_cmp(cpu, slen, dlen, 16);
            if (stopped) cpu->psl |= PSL_V;
            break;
        }

        case 0x30: { /* BSBW displ.bw */
            int32_t d = (int32_t)(int16_t)fetch16(cpu);
            if (cpu->fault.active) break;
            vax_write32(cpu, cpu->r[VAX_SP] - 4u, cpu->r[VAX_PC]);
            if (cpu->fault.active) break;
            cpu->r[VAX_SP] -= 4u;
            cpu->r[VAX_PC] += (uint32_t)d;
            break;
        }
        case 0x31: { /* BRW displ.bw */
            int32_t d = (int32_t)(int16_t)fetch16(cpu);
            if (cpu->fault.active) break;
            cpu->r[VAX_PC] += (uint32_t)d;
            break;
        }
        case 0x32: { /* CVTWL src.rw, dst.wl */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            uint32_t res = (uint32_t)(int32_t)(int16_t)o0.val;
            write_op(cpu, &o1, SZ_L, res); if (cpu->fault.active) break;
            set_cc_full(cpu, ((res == 0) ? PSL_Z : 0u) | ((res & 0x80000000u) ? PSL_N : 0u));
            break;
        }
        case 0x33: { /* CVTWB src.rw, dst.wb */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_W, SZ_B, &o1)) break;
            int16_t sv = (int16_t)o0.val;
            uint8_t res = (uint8_t)sv;
            write_op(cpu, &o1, SZ_B, res); if (cpu->fault.active) break;
            uint32_t cc = ((res == 0) ? PSL_Z : 0u) | ((res & 0x80u) ? PSL_N : 0u) |
                          ((sv != (int16_t)(int8_t)res) ? PSL_V : 0u);
            set_cc_full(cpu, cc);
            check_iv_trap(cpu);
            break;
        }
        case 0x39: { /* MATCHC objlen.rw, objaddr.ab, srclen.rw, srcaddr.ab */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_A, SZ_B, &o1) ||
                !decode_op(cpu, OP_R, SZ_W, &o2) || !decode_op(cpu, OP_A, SZ_B, &o3)) break;
            uint32_t olen = (uint32_t)(o0.val & 0xFFFFu);
            uint32_t obj  = o1.addr;
            uint32_t slen = (uint32_t)(o2.val & 0xFFFFu);
            uint32_t src_a = o3.addr;
            bool found = false;
            if (olen == 0u) {
                found = true;
            } else if (olen <= slen) {
                for (uint32_t pos = 0; pos <= slen - olen; pos++) {
                    bool match = true;
                    for (uint32_t j = 0; j < olen; j++) {
                        uint8_t bo = vax_read8(cpu, obj + j); if (cpu->fault.active) break;
                        uint8_t bs = vax_read8(cpu, src_a + pos + j); if (cpu->fault.active) break;
                        if (bo != bs) { match = false; break; }
                    }
                    if (cpu->fault.active) break;
                    if (match) {
                        found = true;
                        src_a += pos + olen;
                        slen  -= (pos + olen);
                        break;
                    }
                }
            }
            if (cpu->fault.active) break;
            if (found) {
                cpu->r[VAX_R0] = 0;
                cpu->r[VAX_R1] = obj + olen;
                cpu->r[VAX_R2] = slen;
                cpu->r[VAX_R3] = src_a;
                set_cc_full(cpu, PSL_Z);
            } else {
                cpu->r[VAX_R0] = olen;
                cpu->r[VAX_R1] = obj;
                cpu->r[VAX_R2] = 0;
                cpu->r[VAX_R3] = src_a + slen;
                set_cc_full(cpu, 0u);
            }
            break;
        }
        case 0x3A: /* LOCC char.rb, len.rw, addr.ab */
        case 0x3B: /* SKPC char.rb, len.rw, addr.ab */ {
            if (!decode_op(cpu, OP_R, SZ_B, &o0) ||
                !decode_op(cpu, OP_R, SZ_W, &o1) ||
                !decode_op(cpu, OP_A, SZ_B, &o2)) break;
            uint8_t ch = (uint8_t)o0.val;
            uint32_t len = (uint32_t)(o1.val & 0xFFFFu);
            uint32_t addr = o2.addr;
            bool is_locc = (op == 0x3A);
            while (len > 0u) {
                uint8_t b = vax_read8(cpu, addr); if (cpu->fault.active) break;
                if (is_locc ? (b == ch) : (b != ch)) break;
                addr++; len--;
            }
            if (cpu->fault.active) break;
            cpu->r[VAX_R0] = len;
            cpu->r[VAX_R1] = addr;
            set_cc_full(cpu, (len == 0u) ? PSL_Z : 0u);
            break;
        }
        case 0x3C: { /* MOVZWL src.rw, dst.wl */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            uint32_t res = (uint32_t)(o0.val & 0xFFFFu);
            write_op(cpu, &o1, SZ_L, res); if (cpu->fault.active) break;
            set_cc_nz(cpu, res, 0x80000000u);
            break;
        }
        case 0x3D: { /* ACBW limit.rw, add.rw, index.mw, displ.bw */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) ||
                !decode_op(cpu, OP_R, SZ_W, &o1) ||
                !decode_op(cpu, OP_M, SZ_W, &o2)) break;
            int32_t disp = (int32_t)(int16_t)fetch16(cpu); if (cpu->fault.active) break;
            int16_t lim = (int16_t)o0.val;
            int16_t add = (int16_t)o1.val;
            uint32_t saved_c = cpu->psl & PSL_C;
            uint32_t res = do_add(cpu, (uint32_t)o2.val, (uint32_t)o1.val, 0, 16);
            cpu->psl = (cpu->psl & ~PSL_C) | saved_c;
            write_op(cpu, &o2, SZ_W, res); if (cpu->fault.active) break;
            int16_t sres = (int16_t)res;
            if ((add >= 0 && sres <= lim) || (add < 0 && sres >= lim)) {
                cpu->r[VAX_PC] += (uint32_t)disp;
            }
            break;
        }
        case 0x3E: { /* MOVAW src.aw, dst.wl */
            if (!decode_op(cpu, OP_A, SZ_W, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            write_op(cpu, &o1, SZ_L, o0.addr); if (cpu->fault.active) break;
            set_cc_nz(cpu, o0.addr, 0x80000000u);
            break;
        }
        case 0x3F: { /* PUSHAW src.aw */
            if (!decode_op(cpu, OP_A, SZ_W, &o0)) break;
            vax_write32(cpu, cpu->r[VAX_SP] - 4u, o0.addr); if (cpu->fault.active) break;
            cpu->r[VAX_SP] -= 4u;
            set_cc_nz(cpu, o0.addr, 0x80000000u);
            break;
        }

        /* -----------------------------------------------------------------
         * 0x40 .. 0x56: 78132 F-float Instructions
         * ----------------------------------------------------------------- */
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55:
            exec_fp(cpu, (uint8_t)(op - 0x40u), VAX_FP_F);
            break;
        case 0x56: exec_fp_cvt(cpu, VAX_FP_F, VAX_FP_D); break; /* CVTFD */

        /* -----------------------------------------------------------------
         * 0x58, 0x5C..0x5F: ADAWI & Interlocked Self-Relative Queues
         * ----------------------------------------------------------------- */
        case 0x58: { /* ADAWI add.rw, sum.mw */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_M, SZ_W, &o1)) break;
            if (!o1.is_reg && (o1.addr & 1u)) {
                vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false); break;
            }
            uint32_t res = do_add(cpu, (uint32_t)o1.val, (uint32_t)o0.val, 0, 16);
            write_op(cpu, &o1, SZ_W, res);
            break;
        }
        case 0x5C: /* INSQHI entry.ab, header.aq */
        case 0x5D: /* INSQTI entry.ab, header.aq */ {
            if (!decode_op(cpu, OP_A, SZ_B, &o0) || !decode_op(cpu, OP_A, SZ_Q, &o1)) break;
            uint32_t entry = o0.addr, hdr = o1.addr;
            if ((entry & 7u) || (hdr & 7u)) { vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false); break; }
            uint32_t h_flink = vax_read32(cpu, hdr);      if (cpu->fault.active) break;
            uint32_t h_blink = vax_read32(cpu, hdr + 4u); if (cpu->fault.active) break;
            if (h_flink & 1u) { set_cc_full(cpu, PSL_C); break; } /* Secondary interlock busy */
            if (op == 0x5C) {
                uint32_t succ = hdr + h_flink;
                vax_write32(cpu, entry,      succ - entry); if (cpu->fault.active) break;
                vax_write32(cpu, entry + 4u, hdr - entry);  if (cpu->fault.active) break;
                vax_write32(cpu, succ + 4u,  entry - succ); if (cpu->fault.active) break;
                vax_write32(cpu, hdr,        entry - hdr);  if (cpu->fault.active) break;
                set_cc_full(cpu, (h_flink == 0u) ? PSL_Z : 0u);
            } else {
                uint32_t pred = hdr + h_blink;
                vax_write32(cpu, entry,      hdr - entry);  if (cpu->fault.active) break;
                vax_write32(cpu, entry + 4u, pred - entry); if (cpu->fault.active) break;
                vax_write32(cpu, pred,       entry - pred); if (cpu->fault.active) break;
                vax_write32(cpu, hdr + 4u,   entry - hdr);  if (cpu->fault.active) break;
                set_cc_full(cpu, (h_blink == 0u) ? PSL_Z : 0u);
            }
            break;
        }
        case 0x5E: /* REMQHI header.aq, addr.wl */
        case 0x5F: /* REMQTI header.aq, addr.wl */ {
            if (!decode_op(cpu, OP_A, SZ_Q, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            uint32_t hdr = o0.addr;
            if (hdr & 7u) { vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false); break; }
            uint32_t h_flink = vax_read32(cpu, hdr);      if (cpu->fault.active) break;
            uint32_t h_blink = vax_read32(cpu, hdr + 4u); if (cpu->fault.active) break;
            if (h_flink & 1u) { set_cc_full(cpu, PSL_C); break; }
            if (h_flink == 0u) {
                set_cc_full(cpu, PSL_V | PSL_Z);
                break;
            }
            uint32_t entry = (op == 0x5E) ? (hdr + h_flink) : (hdr + h_blink);
            uint32_t e_flink = vax_read32(cpu, entry);      if (cpu->fault.active) break;
            uint32_t e_blink = vax_read32(cpu, entry + 4u); if (cpu->fault.active) break;
            uint32_t succ = entry + e_flink;
            uint32_t pred = entry + e_blink;
            vax_write32(cpu, pred,      succ - pred); if (cpu->fault.active) break;
            vax_write32(cpu, succ + 4u, pred - succ); if (cpu->fault.active) break;
            write_op(cpu, &o1, SZ_L, entry);          if (cpu->fault.active) break;
            uint32_t now_flink = vax_read32(cpu, hdr); if (cpu->fault.active) break;
            set_cc_full(cpu, (now_flink == 0u) ? PSL_Z : 0u);
            break;
        }

        /* -----------------------------------------------------------------
         * 0x60 .. 0x76: 78132 D-float Instructions
         * ----------------------------------------------------------------- */
        case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
        case 0x68: case 0x69: case 0x6A: case 0x6B: case 0x6C: case 0x6D: case 0x6E: case 0x6F:
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75:
            exec_fp(cpu, (uint8_t)(op - 0x60u), VAX_FP_D);
            break;
        case 0x76: exec_fp_cvt(cpu, VAX_FP_D, VAX_FP_F); break; /* CVTDF */

        /* -----------------------------------------------------------------
         * 0x78 .. 0x7F: ASHL, ASHQ, EMUL, EDIV, Quadword Ops
         * ----------------------------------------------------------------- */
        case 0x78: { /* ASHL cnt.rb, src.rl, dst.wl */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1) ||
                !decode_op(cpu, OP_W, SZ_L, &o2)) break;
            int8_t cnt = (int8_t)o0.val;
            int32_t src = (int32_t)o1.val;
            int32_t res = 0;
            bool ovf = false;
            if (cnt == 0) {
                res = src;
            } else if (cnt > 0) {
                if (cnt >= 32) {
                    res = 0;
                    ovf = (src != 0);
                } else {
                    res = (int32_t)((uint32_t)src << cnt);
                    ovf = ((res >> cnt) != src);
                }
            } else {
                int sh = -cnt;
                if (sh >= 32) res = (src < 0) ? -1 : 0;
                else res = src >> sh;
            }
            write_op(cpu, &o2, SZ_L, (uint32_t)res); if (cpu->fault.active) break;
            set_cc_full(cpu, ((res == 0) ? PSL_Z : 0u) | ((res < 0) ? PSL_N : 0u) | (ovf ? PSL_V : 0u));
            check_iv_trap(cpu);
            break;
        }
        case 0x79: { /* ASHQ cnt.rb, src.rq, dst.wq */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_R, SZ_Q, &o1) ||
                !decode_op(cpu, OP_W, SZ_Q, &o2)) break;
            int8_t cnt = (int8_t)o0.val;
            int64_t src = (int64_t)o1.val;
            int64_t res = 0;
            bool ovf = false;
            if (cnt == 0) {
                res = src;
            } else if (cnt > 0) {
                if (cnt >= 64) {
                    res = 0;
                    ovf = (src != 0);
                } else {
                    res = (int64_t)((uint64_t)src << cnt);
                    ovf = ((res >> cnt) != src);
                }
            } else {
                int sh = -cnt;
                if (sh >= 64) res = (src < 0) ? -1ll : 0ll;
                else res = src >> sh;
            }
            write_op(cpu, &o2, SZ_Q, (uint64_t)res); if (cpu->fault.active) break;
            set_cc_full(cpu, ((res == 0) ? PSL_Z : 0u) | ((res < 0) ? PSL_N : 0u) | (ovf ? PSL_V : 0u));
            check_iv_trap(cpu);
            break;
        }
        case 0x7A: { /* EMUL mulr.rl, muld.rl, add.rl, prod.wq */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1) ||
                !decode_op(cpu, OP_R, SZ_L, &o2) || !decode_op(cpu, OP_W, SZ_Q, &o3)) break;
            int64_t res = (int64_t)(int32_t)o0.val * (int64_t)(int32_t)o1.val + (int64_t)(int32_t)o2.val;
            write_op(cpu, &o3, SZ_Q, (uint64_t)res); if (cpu->fault.active) break;
            set_cc_full(cpu, ((res == 0) ? PSL_Z : 0u) | ((res < 0) ? PSL_N : 0u));
            break;
        }
        case 0x7B: { /* EDIV divr.rl, divd.rq, quo.wl, rem.wl */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_Q, &o1) ||
                !decode_op(cpu, OP_W, SZ_L, &o2) || !decode_op(cpu, OP_W, SZ_L, &o3)) break;
            int32_t divr = (int32_t)o0.val;
            int64_t divd = (int64_t)o1.val;
            if (divr == 0) {
                write_op(cpu, &o2, SZ_L, (uint32_t)divd); if (cpu->fault.active) break;
                write_op(cpu, &o3, SZ_L, 0u);             if (cpu->fault.active) break;
                set_cc_full(cpu, PSL_V);
                vax_raise_fault(cpu, SCB_ARITH, 1, ARITH_INTDIV, 0, true);
                break;
            }
            if (divd == INT64_MIN && divr == -1) {
                set_cc_full(cpu, PSL_V);
                check_iv_trap(cpu);
                break;
            }
            int64_t q = divd / (int64_t)divr;
            int64_t r = divd % (int64_t)divr;
            if (q < INT32_MIN || q > INT32_MAX) {
                write_op(cpu, &o2, SZ_L, (uint32_t)divd); if (cpu->fault.active) break;
                write_op(cpu, &o3, SZ_L, 0u);             if (cpu->fault.active) break;
                set_cc_full(cpu, PSL_V);
                check_iv_trap(cpu);
                break;
            }
            write_op(cpu, &o2, SZ_L, (uint32_t)(int32_t)q); if (cpu->fault.active) break;
            write_op(cpu, &o3, SZ_L, (uint32_t)(int32_t)r); if (cpu->fault.active) break;
            set_cc_full(cpu, ((q == 0) ? PSL_Z : 0u) | ((q < 0) ? PSL_N : 0u));
            break;
        }
        case 0x7C: { /* CLRQ */
            if (!decode_op(cpu, OP_W, SZ_Q, &o0)) break;
            write_op(cpu, &o0, SZ_Q, 0ull); if (cpu->fault.active) break;
            set_cc_full(cpu, (cpu->psl & PSL_C) | PSL_Z);
            break;
        }
        case 0x7D: { /* MOVQ */
            if (!decode_op(cpu, OP_R, SZ_Q, &o0) || !decode_op(cpu, OP_W, SZ_Q, &o1)) break;
            write_op(cpu, &o1, SZ_Q, o0.val); if (cpu->fault.active) break;
            set_cc_full(cpu, (cpu->psl & PSL_C) |
                        ((o0.val == 0) ? PSL_Z : 0u) |
                        ((o0.val & (1ull << 63)) ? PSL_N : 0u));
            break;
        }
        case 0x7E: { /* MOVAQ */
            if (!decode_op(cpu, OP_A, SZ_Q, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            write_op(cpu, &o1, SZ_L, o0.addr); if (cpu->fault.active) break;
            set_cc_nz(cpu, o0.addr, 0x80000000u);
            break;
        }
        case 0x7F: { /* PUSHAQ */
            if (!decode_op(cpu, OP_A, SZ_Q, &o0)) break;
            vax_write32(cpu, cpu->r[VAX_SP] - 4u, o0.addr); if (cpu->fault.active) break;
            cpu->r[VAX_SP] -= 4u;
            set_cc_nz(cpu, o0.addr, 0x80000000u);
            break;
        }

        /* -----------------------------------------------------------------
         * 0x80 .. 0x9F: Byte Integer / Logical / CASEB / ROTL / ACBB
         * ----------------------------------------------------------------- */
        case 0x80: case 0x81: /* ADDB2/3 */
        case 0x82: case 0x83: /* SUBB2/3 */
        case 0x84: case 0x85: /* MULB2/3 */
        case 0x86: case 0x87: /* DIVB2/3 */
        case 0x88: case 0x89: /* BISB2/3 */
        case 0x8A: case 0x8B: /* BICB2/3 */
        case 0x8C: case 0x8D: /* XORB2/3 */ {
            bool is3 = (op & 1u) != 0;
            if (!decode_op(cpu, OP_R, SZ_B, &o0)) break;
            if (!decode_op(cpu, is3 ? OP_R : OP_M, SZ_B, &o1)) break;
            if (is3 && !decode_op(cpu, OP_W, SZ_B, &o2)) break;
            vax_op_t *dst = is3 ? &o2 : &o1;
            uint32_t res = 0;
            switch (op & 0xFEu) {
                case 0x80: res = do_add(cpu, (uint32_t)o1.val, (uint32_t)o0.val, 0, 8); break;
                case 0x82: res = do_sub(cpu, (uint32_t)o1.val, (uint32_t)o0.val, 0, 8); break;
                case 0x84: res = do_mul(cpu, (int8_t)o1.val, (int8_t)o0.val, 8); break;
                case 0x86: if (!do_div(cpu, (int8_t)o0.val, (int8_t)o1.val, 8, &res)) goto done_inst; break;
                case 0x88: res = (uint32_t)(o1.val | o0.val) & 0xFFu; set_cc_nz(cpu, res, 0x80u); break;
                case 0x8A: res = (uint32_t)(o1.val & ~o0.val) & 0xFFu; set_cc_nz(cpu, res, 0x80u); break;
                case 0x8C: res = (uint32_t)(o1.val ^ o0.val) & 0xFFu; set_cc_nz(cpu, res, 0x80u); break;
            }
            write_op(cpu, dst, SZ_B, res);
            break;
        }
        case 0x8E: { /* MNEGB */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_W, SZ_B, &o1)) break;
            uint32_t res = do_sub(cpu, 0u, (uint32_t)o0.val, 0, 8);
            write_op(cpu, &o1, SZ_B, res);
            break;
        }
        case 0x8F: { /* CASEB sel.rb, base.rb, lim.rb */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_R, SZ_B, &o1) ||
                !decode_op(cpu, OP_R, SZ_B, &o2)) break;
            uint32_t tmp = ((uint32_t)o0.val - (uint32_t)o1.val) & 0xFFu;
            uint32_t lim = (uint32_t)o2.val & 0xFFu;
            do_cmp(cpu, tmp, lim, 8);
            if (tmp <= lim) {
                int32_t d = (int32_t)(int16_t)vax_read16(cpu, cpu->r[VAX_PC] + tmp * 2u);
                if (cpu->fault.active) break;
                cpu->r[VAX_PC] += (uint32_t)d;
            } else {
                cpu->r[VAX_PC] += (lim + 1u) * 2u;
            }
            break;
        }
        case 0x90: { /* MOVB */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_W, SZ_B, &o1)) break;
            write_op(cpu, &o1, SZ_B, o0.val); if (cpu->fault.active) break;
            set_cc_nz(cpu, (uint32_t)o0.val & 0xFFu, 0x80u);
            break;
        }
        case 0x91: { /* CMPB */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_R, SZ_B, &o1)) break;
            do_cmp(cpu, (uint32_t)o0.val, (uint32_t)o1.val, 8);
            break;
        }
        case 0x92: { /* MCOMB */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_W, SZ_B, &o1)) break;
            uint32_t res = (~(uint32_t)o0.val) & 0xFFu;
            write_op(cpu, &o1, SZ_B, res); if (cpu->fault.active) break;
            set_cc_nz(cpu, res, 0x80u);
            break;
        }
        case 0x93: { /* BITB */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_R, SZ_B, &o1)) break;
            set_cc_nz(cpu, (uint32_t)(o0.val & o1.val) & 0xFFu, 0x80u);
            break;
        }
        case 0x94: { /* CLRB */
            if (!decode_op(cpu, OP_W, SZ_B, &o0)) break;
            write_op(cpu, &o0, SZ_B, 0); if (cpu->fault.active) break;
            set_cc_full(cpu, (cpu->psl & PSL_C) | PSL_Z);
            break;
        }
        case 0x95: { /* TSTB */
            if (!decode_op(cpu, OP_R, SZ_B, &o0)) break;
            uint32_t v = (uint32_t)o0.val & 0xFFu;
            set_cc_full(cpu, ((v == 0) ? PSL_Z : 0u) | ((v & 0x80u) ? PSL_N : 0u));
            break;
        }
        case 0x96: { /* INCB */
            if (!decode_op(cpu, OP_M, SZ_B, &o0)) break;
            uint32_t res = do_add(cpu, (uint32_t)o0.val, 1u, 0, 8);
            write_op(cpu, &o0, SZ_B, res);
            break;
        }
        case 0x97: { /* DECB */
            if (!decode_op(cpu, OP_M, SZ_B, &o0)) break;
            uint32_t res = do_sub(cpu, (uint32_t)o0.val, 1u, 0, 8);
            write_op(cpu, &o0, SZ_B, res);
            break;
        }
        case 0x98: { /* CVTBL */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            uint32_t res = (uint32_t)(int32_t)(int8_t)o0.val;
            write_op(cpu, &o1, SZ_L, res); if (cpu->fault.active) break;
            set_cc_full(cpu, ((res == 0) ? PSL_Z : 0u) | ((res & 0x80000000u) ? PSL_N : 0u));
            break;
        }
        case 0x99: { /* CVTBW */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_W, SZ_W, &o1)) break;
            uint16_t res = (uint16_t)(int16_t)(int8_t)o0.val;
            write_op(cpu, &o1, SZ_W, res); if (cpu->fault.active) break;
            set_cc_full(cpu, ((res == 0) ? PSL_Z : 0u) | ((res & 0x8000u) ? PSL_N : 0u));
            break;
        }
        case 0x9A: { /* MOVZBL */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            uint32_t res = (uint32_t)(o0.val & 0xFFu);
            write_op(cpu, &o1, SZ_L, res); if (cpu->fault.active) break;
            set_cc_nz(cpu, res, 0x80000000u);
            break;
        }
        case 0x9B: { /* MOVZBW */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_W, SZ_W, &o1)) break;
            uint32_t res = (uint32_t)(o0.val & 0xFFu);
            write_op(cpu, &o1, SZ_W, res); if (cpu->fault.active) break;
            set_cc_nz(cpu, res, 0x8000u);
            break;
        }
        case 0x9C: { /* ROTL cnt.rb, src.rl, dst.wl */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1) ||
                !decode_op(cpu, OP_W, SZ_L, &o2)) break;
            uint32_t sh = (uint32_t)((int8_t)o0.val) & 31u;
            uint32_t v = (uint32_t)o1.val;
            uint32_t res = (sh == 0u) ? v : ((v << sh) | (v >> (32u - sh)));
            write_op(cpu, &o2, SZ_L, res); if (cpu->fault.active) break;
            set_cc_nz(cpu, res, 0x80000000u);
            break;
        }
        case 0x9D: { /* ACBB */
            if (!decode_op(cpu, OP_R, SZ_B, &o0) || !decode_op(cpu, OP_R, SZ_B, &o1) ||
                !decode_op(cpu, OP_M, SZ_B, &o2)) break;
            int32_t disp = (int32_t)(int16_t)fetch16(cpu); if (cpu->fault.active) break;
            int8_t lim = (int8_t)o0.val, add = (int8_t)o1.val;
            uint32_t sc = cpu->psl & PSL_C;
            uint32_t res = do_add(cpu, (uint32_t)o2.val, (uint32_t)o1.val, 0, 8);
            cpu->psl = (cpu->psl & ~PSL_C) | sc;
            write_op(cpu, &o2, SZ_B, res); if (cpu->fault.active) break;
            int8_t sres = (int8_t)res;
            if ((add >= 0 && sres <= lim) || (add < 0 && sres >= lim)) cpu->r[VAX_PC] += (uint32_t)disp;
            break;
        }
        case 0x9E: { /* MOVAB */
            if (!decode_op(cpu, OP_A, SZ_B, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            write_op(cpu, &o1, SZ_L, o0.addr); if (cpu->fault.active) break;
            set_cc_nz(cpu, o0.addr, 0x80000000u);
            break;
        }
        case 0x9F: { /* PUSHAB */
            if (!decode_op(cpu, OP_A, SZ_B, &o0)) break;
            vax_write32(cpu, cpu->r[VAX_SP] - 4u, o0.addr); if (cpu->fault.active) break;
            cpu->r[VAX_SP] -= 4u;
            set_cc_nz(cpu, o0.addr, 0x80000000u);
            break;
        }

        /* -----------------------------------------------------------------
         * 0xA0 .. 0xBF: Word Ops, BIS/BICPSW, PUSHR/POPR, CHMx
         * ----------------------------------------------------------------- */
        case 0xA0: case 0xA1: /* ADDW2/3 */
        case 0xA2: case 0xA3: /* SUBW2/3 */
        case 0xA4: case 0xA5: /* MULW2/3 */
        case 0xA6: case 0xA7: /* DIVW2/3 */
        case 0xA8: case 0xA9: /* BISW2/3 */
        case 0xAA: case 0xAB: /* BICW2/3 */
        case 0xAC: case 0xAD: /* XORW2/3 */ {
            bool is3 = (op & 1u) != 0;
            if (!decode_op(cpu, OP_R, SZ_W, &o0)) break;
            if (!decode_op(cpu, is3 ? OP_R : OP_M, SZ_W, &o1)) break;
            if (is3 && !decode_op(cpu, OP_W, SZ_W, &o2)) break;
            vax_op_t *dst = is3 ? &o2 : &o1;
            uint32_t res = 0;
            switch (op & 0xFEu) {
                case 0xA0: res = do_add(cpu, (uint32_t)o1.val, (uint32_t)o0.val, 0, 16); break;
                case 0xA2: res = do_sub(cpu, (uint32_t)o1.val, (uint32_t)o0.val, 0, 16); break;
                case 0xA4: res = do_mul(cpu, (int16_t)o1.val, (int16_t)o0.val, 16); break;
                case 0xA6: if (!do_div(cpu, (int16_t)o0.val, (int16_t)o1.val, 16, &res)) goto done_inst; break;
                case 0xA8: res = (uint32_t)(o1.val | o0.val) & 0xFFFFu; set_cc_nz(cpu, res, 0x8000u); break;
                case 0xAA: res = (uint32_t)(o1.val & ~o0.val) & 0xFFFFu; set_cc_nz(cpu, res, 0x8000u); break;
                case 0xAC: res = (uint32_t)(o1.val ^ o0.val) & 0xFFFFu; set_cc_nz(cpu, res, 0x8000u); break;
            }
            write_op(cpu, dst, SZ_W, res);
            break;
        }
        case 0xAE: { /* MNEGW */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_W, SZ_W, &o1)) break;
            uint32_t res = do_sub(cpu, 0u, (uint32_t)o0.val, 0, 16);
            write_op(cpu, &o1, SZ_W, res);
            break;
        }
        case 0xAF: { /* CASEW */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_R, SZ_W, &o1) ||
                !decode_op(cpu, OP_R, SZ_W, &o2)) break;
            uint32_t tmp = ((uint32_t)o0.val - (uint32_t)o1.val) & 0xFFFFu;
            uint32_t lim = (uint32_t)o2.val & 0xFFFFu;
            do_cmp(cpu, tmp, lim, 16);
            if (tmp <= lim) {
                int32_t d = (int32_t)(int16_t)vax_read16(cpu, cpu->r[VAX_PC] + tmp * 2u);
                if (cpu->fault.active) break;
                cpu->r[VAX_PC] += (uint32_t)d;
            } else {
                cpu->r[VAX_PC] += (lim + 1u) * 2u;
            }
            break;
        }
        case 0xB0: { /* MOVW */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_W, SZ_W, &o1)) break;
            write_op(cpu, &o1, SZ_W, o0.val); if (cpu->fault.active) break;
            set_cc_nz(cpu, (uint32_t)o0.val & 0xFFFFu, 0x8000u);
            break;
        }
        case 0xB1: { /* CMPW */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_R, SZ_W, &o1)) break;
            do_cmp(cpu, (uint32_t)o0.val, (uint32_t)o1.val, 16);
            break;
        }
        case 0xB2: { /* MCOMW */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_W, SZ_W, &o1)) break;
            uint32_t res = (~(uint32_t)o0.val) & 0xFFFFu;
            write_op(cpu, &o1, SZ_W, res); if (cpu->fault.active) break;
            set_cc_nz(cpu, res, 0x8000u);
            break;
        }
        case 0xB3: { /* BITW */
            if (!decode_op(cpu, OP_R, SZ_W, &o0) || !decode_op(cpu, OP_R, SZ_W, &o1)) break;
            set_cc_nz(cpu, (uint32_t)(o0.val & o1.val) & 0xFFFFu, 0x8000u);
            break;
        }
        case 0xB4: { /* CLRW */
            if (!decode_op(cpu, OP_W, SZ_W, &o0)) break;
            write_op(cpu, &o0, SZ_W, 0); if (cpu->fault.active) break;
            set_cc_full(cpu, (cpu->psl & PSL_C) | PSL_Z);
            break;
        }
        case 0xB5: { /* TSTW */
            if (!decode_op(cpu, OP_R, SZ_W, &o0)) break;
            uint32_t v = (uint32_t)o0.val & 0xFFFFu;
            set_cc_full(cpu, ((v == 0) ? PSL_Z : 0u) | ((v & 0x8000u) ? PSL_N : 0u));
            break;
        }
        case 0xB6: { /* INCW */
            if (!decode_op(cpu, OP_M, SZ_W, &o0)) break;
            uint32_t res = do_add(cpu, (uint32_t)o0.val, 1u, 0, 16);
            write_op(cpu, &o0, SZ_W, res);
            break;
        }
        case 0xB7: { /* DECW */
            if (!decode_op(cpu, OP_M, SZ_W, &o0)) break;
            uint32_t res = do_sub(cpu, (uint32_t)o0.val, 1u, 0, 16);
            write_op(cpu, &o0, SZ_W, res);
            break;
        }
        case 0xB8: /* BISPSW mask.rw */
        case 0xB9: /* BICPSW mask.rw */ {
            if (!decode_op(cpu, OP_R, SZ_W, &o0)) break;
            if (o0.val & 0xFF00u) { vax_raise_fault(cpu, SCB_RESOPND, 0, 0, 0, false); break; }
            if (op == 0xB8) cpu->psl |= ((uint32_t)o0.val & 0xFFu);
            else            cpu->psl &= ~((uint32_t)o0.val & 0xFFu);
            break;
        }
        case 0xBA: { /* POPR mask.rw */
            if (!decode_op(cpu, OP_R, SZ_W, &o0)) break;
            uint32_t mask = (uint32_t)o0.val & 0x7FFFu;
            uint32_t sp = cpu->r[VAX_SP];
            uint32_t vals[15];
            for (int i = 0; i < 15; i++) {
                if (mask & (1u << i)) {
                    vals[i] = vax_read32(cpu, sp);
                    if (cpu->fault.active) break;
                    sp += 4u;
                }
            }
            if (cpu->fault.active) break;
            cpu->r[VAX_SP] = sp;
            for (int i = 0; i < 15; i++) {
                if (mask & (1u << i)) cpu->r[i] = vals[i];
            }
            break;
        }
        case 0xBB: { /* PUSHR mask.rw */
            if (!decode_op(cpu, OP_R, SZ_W, &o0)) break;
            uint32_t mask = (uint32_t)o0.val & 0x7FFFu;
            uint32_t sp = cpu->r[VAX_SP];
            for (int i = 14; i >= 0; i--) {
                if (mask & (1u << i)) {
                    sp -= 4u;
                    vax_write32(cpu, sp, cpu->r[i]);
                    if (cpu->fault.active) break;
                }
            }
            if (!cpu->fault.active) cpu->r[VAX_SP] = sp;
            break;
        }
        case 0xBC: case 0xBD: case 0xBE: case 0xBF: { /* CHMK/E/S/U */
            if (!decode_op(cpu, OP_R, SZ_W, &o0)) break;
            exec_chm(cpu, (uint32_t)(op - 0xBCu), (int32_t)(int16_t)o0.val);
            suppress_tp = true;
            break;
        }

        /* -----------------------------------------------------------------
         * 0xC0 .. 0xDF: Longword Ops, ADWC, SBWC, MTPR, MFPR, MOVPSL, PUSHL
         * ----------------------------------------------------------------- */
        case 0xC0: case 0xC1: /* ADDL2/3 */
        case 0xC2: case 0xC3: /* SUBL2/3 */
        case 0xC4: case 0xC5: /* MULL2/3 */
        case 0xC6: case 0xC7: /* DIVL2/3 */
        case 0xC8: case 0xC9: /* BISL2/3 */
        case 0xCA: case 0xCB: /* BICL2/3 */
        case 0xCC: case 0xCD: /* XORL2/3 */ {
            bool is3 = (op & 1u) != 0;
            if (!decode_op(cpu, OP_R, SZ_L, &o0)) break;
            if (!decode_op(cpu, is3 ? OP_R : OP_M, SZ_L, &o1)) break;
            if (is3 && !decode_op(cpu, OP_W, SZ_L, &o2)) break;
            vax_op_t *dst = is3 ? &o2 : &o1;
            uint32_t res = 0;
            switch (op & 0xFEu) {
                case 0xC0: res = do_add(cpu, (uint32_t)o1.val, (uint32_t)o0.val, 0, 32); break;
                case 0xC2: res = do_sub(cpu, (uint32_t)o1.val, (uint32_t)o0.val, 0, 32); break;
                case 0xC4: res = do_mul(cpu, (int32_t)o1.val, (int32_t)o0.val, 32); break;
                case 0xC6: if (!do_div(cpu, (int32_t)o0.val, (int32_t)o1.val, 32, &res)) goto done_inst; break;
                case 0xC8: res = (uint32_t)(o1.val | o0.val); set_cc_nz(cpu, res, 0x80000000u); break;
                case 0xCA: res = (uint32_t)(o1.val & ~o0.val); set_cc_nz(cpu, res, 0x80000000u); break;
                case 0xCC: res = (uint32_t)(o1.val ^ o0.val); set_cc_nz(cpu, res, 0x80000000u); break;
            }
            write_op(cpu, dst, SZ_L, res);
            break;
        }
        case 0xCE: { /* MNEGL */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            uint32_t res = do_sub(cpu, 0u, (uint32_t)o0.val, 0, 32);
            write_op(cpu, &o1, SZ_L, res);
            break;
        }
        case 0xCF: { /* CASEL */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1) ||
                !decode_op(cpu, OP_R, SZ_L, &o2)) break;
            uint32_t tmp = (uint32_t)o0.val - (uint32_t)o1.val;
            uint32_t lim = (uint32_t)o2.val;
            do_cmp(cpu, tmp, lim, 32);
            if (tmp <= lim) {
                int32_t d = (int32_t)(int16_t)vax_read16(cpu, cpu->r[VAX_PC] + tmp * 2u);
                if (cpu->fault.active) break;
                cpu->r[VAX_PC] += (uint32_t)d;
            } else {
                cpu->r[VAX_PC] += (lim + 1u) * 2u;
            }
            break;
        }
        case 0xD0: { /* MOVL */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            write_op(cpu, &o1, SZ_L, o0.val); if (cpu->fault.active) break;
            set_cc_nz(cpu, (uint32_t)o0.val, 0x80000000u);
            break;
        }
        case 0xD1: { /* CMPL */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1)) break;
            do_cmp(cpu, (uint32_t)o0.val, (uint32_t)o1.val, 32);
            break;
        }
        case 0xD2: { /* MCOML */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            uint32_t res = ~(uint32_t)o0.val;
            write_op(cpu, &o1, SZ_L, res); if (cpu->fault.active) break;
            set_cc_nz(cpu, res, 0x80000000u);
            break;
        }
        case 0xD3: { /* BITL */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1)) break;
            set_cc_nz(cpu, (uint32_t)(o0.val & o1.val), 0x80000000u);
            break;
        }
        case 0xD4: { /* CLRL */
            if (!decode_op(cpu, OP_W, SZ_L, &o0)) break;
            write_op(cpu, &o0, SZ_L, 0); if (cpu->fault.active) break;
            set_cc_full(cpu, (cpu->psl & PSL_C) | PSL_Z);
            break;
        }
        case 0xD5: { /* TSTL */
            if (!decode_op(cpu, OP_R, SZ_L, &o0)) break;
            uint32_t v = (uint32_t)o0.val;
            set_cc_full(cpu, ((v == 0) ? PSL_Z : 0u) | ((v & 0x80000000u) ? PSL_N : 0u));
            break;
        }
        case 0xD6: { /* INCL */
            if (!decode_op(cpu, OP_M, SZ_L, &o0)) break;
            uint32_t res = do_add(cpu, (uint32_t)o0.val, 1u, 0, 32);
            write_op(cpu, &o0, SZ_L, res);
            break;
        }
        case 0xD7: { /* DECL */
            if (!decode_op(cpu, OP_M, SZ_L, &o0)) break;
            uint32_t res = do_sub(cpu, (uint32_t)o0.val, 1u, 0, 32);
            write_op(cpu, &o0, SZ_L, res);
            break;
        }
        case 0xD8: { /* ADWC */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_M, SZ_L, &o1)) break;
            uint32_t res = do_add(cpu, (uint32_t)o1.val, (uint32_t)o0.val, (cpu->psl & PSL_C) ? 1u : 0u, 32);
            write_op(cpu, &o1, SZ_L, res);
            break;
        }
        case 0xD9: { /* SBWC */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_M, SZ_L, &o1)) break;
            uint32_t res = do_sub(cpu, (uint32_t)o1.val, (uint32_t)o0.val, (cpu->psl & PSL_C) ? 1u : 0u, 32);
            write_op(cpu, &o1, SZ_L, res);
            break;
        }
        case 0xDA: { /* MTPR src.rl, procreg.rl */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1)) break;
            exec_mtpr(cpu, (uint32_t)o0.val, (uint32_t)o1.val);
            break;
        }
        case 0xDB: { /* MFPR procreg.rl, dst.wl */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            uint32_t val = exec_mfpr(cpu, (uint32_t)o0.val);
            if (cpu->fault.active) break;
            write_op(cpu, &o1, SZ_L, val); if (cpu->fault.active) break;
            set_cc_nz(cpu, val, 0x80000000u);
            break;
        }
        case 0xDC: { /* MOVPSL dst.wl */
            if (!decode_op(cpu, OP_W, SZ_L, &o0)) break;
            write_op(cpu, &o0, SZ_L, cpu->psl);
            break;
        }
        case 0xDD: { /* PUSHL src.rl */
            if (!decode_op(cpu, OP_R, SZ_L, &o0)) break;
            vax_write32(cpu, cpu->r[VAX_SP] - 4u, (uint32_t)o0.val);
            if (cpu->fault.active) break;
            cpu->r[VAX_SP] -= 4u;
            set_cc_nz(cpu, (uint32_t)o0.val, 0x80000000u);
            break;
        }
        case 0xDE: { /* MOVAL */
            if (!decode_op(cpu, OP_A, SZ_L, &o0) || !decode_op(cpu, OP_W, SZ_L, &o1)) break;
            write_op(cpu, &o1, SZ_L, o0.addr); if (cpu->fault.active) break;
            set_cc_nz(cpu, o0.addr, 0x80000000u);
            break;
        }
        case 0xDF: { /* PUSHAL */
            if (!decode_op(cpu, OP_A, SZ_L, &o0)) break;
            vax_write32(cpu, cpu->r[VAX_SP] - 4u, o0.addr); if (cpu->fault.active) break;
            cpu->r[VAX_SP] -= 4u;
            set_cc_nz(cpu, o0.addr, 0x80000000u);
            break;
        }

        /* -----------------------------------------------------------------
         * 0xE0 .. 0xFF: Bit Tests/Fields, Loops, CALLG/CALLS, XFC, Prefixes
         * ----------------------------------------------------------------- */
        case 0xE0: case 0xE1: case 0xE2: case 0xE3:
        case 0xE4: case 0xE5: case 0xE6: case 0xE7: { /* BBS/BBC/BBSS/BBCS/BBSC/BBCC/BBSSI/BBCCI */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_VB, SZ_B, &o1)) break;
            int32_t disp = (int32_t)(int8_t)fetch8(cpu); if (cpu->fault.active) break;
            int32_t pos = (int32_t)o0.val;
            uint32_t bit = 0;
            if (!bitfield_read(cpu, pos, 1u, &o1, &bit)) break;
            /* Modify bit for BBSS/BBCS/BBSC/BBCC/BBSSI/BBCCI */
            if (op == 0xE2 || op == 0xE3 || op == 0xE6) {
                if (!bitfield_write(cpu, pos, 1u, &o1, 1u)) break;
            } else if (op == 0xE4 || op == 0xE5 || op == 0xE7) {
                if (!bitfield_write(cpu, pos, 1u, &o1, 0u)) break;
            }
            bool want_set = (op == 0xE0 || op == 0xE2 || op == 0xE4 || op == 0xE6);
            if ((bit != 0) == want_set) {
                cpu->r[VAX_PC] += (uint32_t)disp;
            }
            break;
        }
        case 0xE8: /* BLBS src.rl, displ.bb */
        case 0xE9: /* BLBC src.rl, displ.bb */ {
            if (!decode_op(cpu, OP_R, SZ_L, &o0)) break;
            int32_t disp = (int32_t)(int8_t)fetch8(cpu); if (cpu->fault.active) break;
            bool lsb = (o0.val & 1u) != 0;
            if ((op == 0xE8) ? lsb : !lsb) cpu->r[VAX_PC] += (uint32_t)disp;
            break;
        }
        case 0xEA: /* FFS */
        case 0xEB: /* FFC */ {
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_B, &o1) ||
                !decode_op(cpu, OP_VB, SZ_B, &o2) || !decode_op(cpu, OP_W, SZ_L, &o3)) break;
            int32_t pos = (int32_t)o0.val;
            uint32_t size = (uint32_t)(o1.val & 0xFFu);
            uint32_t fld = 0;
            if (!bitfield_read(cpu, pos, size, &o2, &fld)) break;
            bool find_set = (op == 0xEA);
            uint32_t i;
            for (i = 0; i < size; i++) {
                bool b = ((fld >> i) & 1u) != 0;
                if (b == find_set) break;
            }
            write_op(cpu, &o3, SZ_L, (uint32_t)(pos + (int32_t)i));
            if (cpu->fault.active) break;
            set_cc_full(cpu, (i == size) ? PSL_Z : 0u);
            break;
        }
        case 0xEC: /* CMPV */
        case 0xED: /* CMPZV */ {
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_B, &o1) ||
                !decode_op(cpu, OP_VB, SZ_B, &o2) || !decode_op(cpu, OP_R, SZ_L, &o3)) break;
            uint32_t size = (uint32_t)(o1.val & 0xFFu);
            uint32_t fld = 0;
            if (!bitfield_read(cpu, (int32_t)o0.val, size, &o2, &fld)) break;
            if (op == 0xEC && size > 0u && size < 32u && (fld & (1u << (size - 1u)))) {
                fld |= ~((1u << size) - 1u);
            }
            do_cmp(cpu, fld, (uint32_t)o3.val, 32);
            break;
        }
        case 0xEE: /* EXTV */
        case 0xEF: /* EXTZV */ {
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_B, &o1) ||
                !decode_op(cpu, OP_VB, SZ_B, &o2) || !decode_op(cpu, OP_W, SZ_L, &o3)) break;
            uint32_t size = (uint32_t)(o1.val & 0xFFu);
            uint32_t fld = 0;
            if (!bitfield_read(cpu, (int32_t)o0.val, size, &o2, &fld)) break;
            if (op == 0xEE && size > 0u && size < 32u && (fld & (1u << (size - 1u)))) {
                fld |= ~((1u << size) - 1u);
            }
            write_op(cpu, &o3, SZ_L, fld); if (cpu->fault.active) break;
            set_cc_nz(cpu, fld, 0x80000000u);
            break;
        }
        case 0xF0: { /* INSV src.rl, pos.rl, size.rb, base.vb */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1) ||
                !decode_op(cpu, OP_R, SZ_B, &o2) || !decode_op(cpu, OP_VB, SZ_B, &o3)) break;
            bitfield_write(cpu, (int32_t)o1.val, (uint32_t)(o2.val & 0xFFu), &o3, (uint32_t)o0.val);
            break;
        }
        case 0xF1: { /* ACBL limit.rl, add.rl, index.ml, displ.bw */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_R, SZ_L, &o1) ||
                !decode_op(cpu, OP_M, SZ_L, &o2)) break;
            int32_t disp = (int32_t)(int16_t)fetch16(cpu); if (cpu->fault.active) break;
            int32_t lim = (int32_t)o0.val, add = (int32_t)o1.val;
            uint32_t sc = cpu->psl & PSL_C;
            uint32_t res = do_add(cpu, (uint32_t)o2.val, (uint32_t)o1.val, 0, 32);
            cpu->psl = (cpu->psl & ~PSL_C) | sc;
            write_op(cpu, &o2, SZ_L, res); if (cpu->fault.active) break;
            int32_t sres = (int32_t)res;
            if ((add >= 0 && sres <= lim) || (add < 0 && sres >= lim)) cpu->r[VAX_PC] += (uint32_t)disp;
            break;
        }
        case 0xF2: /* AOBLSS limit.rl, index.ml, displ.bb */
        case 0xF3: /* AOBLEQ limit.rl, index.ml, displ.bb */ {
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_M, SZ_L, &o1)) break;
            int32_t disp = (int32_t)(int8_t)fetch8(cpu); if (cpu->fault.active) break;
            uint32_t sc = cpu->psl & PSL_C;
            uint32_t res = do_add(cpu, (uint32_t)o1.val, 1u, 0, 32);
            cpu->psl = (cpu->psl & ~PSL_C) | sc;
            write_op(cpu, &o1, SZ_L, res); if (cpu->fault.active) break;
            int32_t sres = (int32_t)res, lim = (int32_t)o0.val;
            if ((op == 0xF2) ? (sres < lim) : (sres <= lim)) cpu->r[VAX_PC] += (uint32_t)disp;
            break;
        }
        case 0xF4: /* SOBGEQ index.ml, displ.bb */
        case 0xF5: /* SOBGTR index.ml, displ.bb */ {
            if (!decode_op(cpu, OP_M, SZ_L, &o0)) break;
            int32_t disp = (int32_t)(int8_t)fetch8(cpu); if (cpu->fault.active) break;
            uint32_t sc = cpu->psl & PSL_C;
            uint32_t res = do_sub(cpu, (uint32_t)o0.val, 1u, 0, 32);
            cpu->psl = (cpu->psl & ~PSL_C) | sc;
            write_op(cpu, &o0, SZ_L, res); if (cpu->fault.active) break;
            int32_t sres = (int32_t)res;
            if ((op == 0xF4) ? (sres >= 0) : (sres > 0)) cpu->r[VAX_PC] += (uint32_t)disp;
            break;
        }
        case 0xF6: { /* CVTLB */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_W, SZ_B, &o1)) break;
            int32_t sv = (int32_t)o0.val;
            uint8_t res = (uint8_t)sv;
            write_op(cpu, &o1, SZ_B, res); if (cpu->fault.active) break;
            uint32_t cc = ((res == 0) ? PSL_Z : 0u) | ((res & 0x80u) ? PSL_N : 0u) |
                          ((sv != (int32_t)(int8_t)res) ? PSL_V : 0u);
            set_cc_full(cpu, cc);
            check_iv_trap(cpu);
            break;
        }
        case 0xF7: { /* CVTLW */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_W, SZ_W, &o1)) break;
            int32_t sv = (int32_t)o0.val;
            uint16_t res = (uint16_t)sv;
            write_op(cpu, &o1, SZ_W, res); if (cpu->fault.active) break;
            uint32_t cc = ((res == 0) ? PSL_Z : 0u) | ((res & 0x8000u) ? PSL_N : 0u) |
                          ((sv != (int32_t)(int16_t)res) ? PSL_V : 0u);
            set_cc_full(cpu, cc);
            check_iv_trap(cpu);
            break;
        }
        case 0xFA: { /* CALLG arglist.ab, dst.ab */
            if (!decode_op(cpu, OP_A, SZ_B, &o0) || !decode_op(cpu, OP_A, SZ_B, &o1)) break;
            exec_call(cpu, false, o0.addr, o1.addr);
            break;
        }
        case 0xFB: { /* CALLS numarg.rl, dst.ab */
            if (!decode_op(cpu, OP_R, SZ_L, &o0) || !decode_op(cpu, OP_A, SZ_B, &o1)) break;
            exec_call(cpu, true, (uint32_t)o0.val, o1.addr);
            break;
        }
        case 0xFC: /* XFC */
            vax_raise_fault(cpu, SCB_XFC, 0, 0, 0, false);
            break;

        case 0xFD: /* 2-byte extended opcode (G-float, BUGL) */
            exec_fd_opcode(cpu);
            break;

        case 0xFE: { /* 0xFEFF BUGW */
            uint8_t op2 = fetch8(cpu);
            if (!cpu->fault.active && op2 == 0xFFu) {
                if (decode_op(cpu, OP_R, SZ_W, &o0)) {
                    vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
                }
            } else if (!cpu->fault.active) {
                vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
            }
            break;
        }

        /* MicroVAX II Omitted / Emulated Opcodes (Decimal, EDITPC) */
        case 0x08: case 0x09:
        case 0x20: case 0x21: case 0x22: case 0x23:
        case 0x24: case 0x25: case 0x26: case 0x27:
        case 0x34: case 0x35: case 0x36: case 0x37:
        case 0x38: case 0xF8: case 0xF9:
            if (cpu->trap_unimpl_to_scb) {
                vax_raise_fault(cpu, SCB_EMULATE, 0, 0, 0, false);
            } else {
                cpu->stop_reason = VAX_STOP_UNIMPL;
                cpu->halt_pc = cpu->inst_pc;
            }
            break;

        default:
            if (cpu->trap_unimpl_to_scb) {
                vax_raise_fault(cpu, SCB_RESOP, 0, 0, 0, false);
            } else {
                cpu->stop_reason = VAX_STOP_UNIMPL;
                cpu->halt_pc = cpu->inst_pc;
            }
            break;
    }

done_inst:
    if (cpu->fault.active) {
        deliver_pending_fault(cpu);
    } else if (cpu->bus && cpu->bus->nxm_fault) {
        uint32_t bad_pa = cpu->bus->nxm_addr;
        bool is_wr = cpu->bus->nxm_is_write;
        cpu->bus->nxm_fault = false;
        if (cpu->dbg) {
            vax_dbg_on_nxm(cpu->dbg, bad_pa, is_wr, cpu->inst_pc);
        }
        if (cpu->scbb != 0u || vax_phys_read32(cpu->bus, SCB_MCHK) != 0u) {
            push_mchk_frame(cpu, is_wr ? 0x80u : 0x82u, bad_pa);
        }
    } else if (cpu->stop_reason == VAX_STOP_NONE) {
        cpu->inst_count++;
        if (trace_arm && !suppress_tp) {
            cpu->psl |= PSL_TP;
        }
        if (cpu->dbg && cpu->dbg->wp_triggered) {
            cpu->dbg->wp_triggered = false;
            cpu->stop_reason = VAX_STOP_WATCHPOINT;
            cpu->halt_pc = cpu->inst_pc;
        }
    }
    return cpu->stop_reason;
}

vax_stop_reason_t vax_cpu_run(vax_cpu_t *cpu, uint32_t max_steps,
                              bool (*poll_break)(void *ctx), void *poll_ctx) {
    bool skip_first_bp = (cpu->stop_reason == VAX_STOP_BREAKPOINT);
    cpu->stop_reason = VAX_STOP_NONE;
    uint32_t steps = 0;
    uint32_t poll_cnt = 0;

    for (;;) {
        if (cpu->dbg && cpu->dbg->bp_count > 0) {
            if (skip_first_bp) {
                skip_first_bp = false;
            } else if (vax_dbg_check_bp(cpu->dbg, cpu->r[VAX_PC])) {
                cpu->stop_reason = VAX_STOP_BREAKPOINT;
                cpu->halt_pc = cpu->r[VAX_PC];
                return VAX_STOP_BREAKPOINT;
            }
        }

        vax_stop_reason_t st = vax_cpu_step(cpu);
        if (st != VAX_STOP_NONE) return st;

        steps++;
        if (max_steps > 0u && steps >= max_steps) {
            return VAX_STOP_STEP_LIMIT;
        }

        if (++poll_cnt >= 2048u) {
            poll_cnt = 0u;
            if (cpu->con.rx_poll && !(cpu->rxcs & CON_CSR_DONE)) {
                int ch = cpu->con.rx_poll(cpu->con.ctx);
                if (ch >= 0) {
                    if (ch == 0x10) { /* Ctrl-P: MicroVAX II Console Break! */
                        /* Halts are disabled in the ROM itself: there it leaves the simulation */
                        if (cpu->rom_console &&
                            (cpu->r[VAX_PC] & ~(KA630_ROM_SIZE - 1u)) != KA630_ROM_BASE) {
                            enter_rom_console(cpu, HALT_EXTERNAL);
                            continue;
                        }
                        cpu->stop_reason = VAX_STOP_BREAK;
                        cpu->halt_pc = cpu->r[VAX_PC];
                        return VAX_STOP_BREAK;
                    }
                    vax_cpu_console_rx(cpu, (uint8_t)ch);
                }
            }
            if (poll_break && poll_break(poll_ctx)) {
                cpu->stop_reason = VAX_STOP_BREAK;
                cpu->halt_pc = cpu->r[VAX_PC];
                return VAX_STOP_BREAK;
            }
        }
    }
}
