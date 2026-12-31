#include "agc_defs.h"
#include <string.h>

/* =========================================================================
 * Apollo Guidance Computer (AGC) Block II CPU Emulator Core
 * ========================================================================= */

static const uint16_t k_irq_vectors[AGC_IRQ_COUNT] = {
    AGC_VEC_T6RUPT,
    AGC_VEC_T5RUPT,
    AGC_VEC_T3RUPT,
    AGC_VEC_T4RUPT,
    AGC_VEC_KEYRUPT1,
    AGC_VEC_KEYRUPT2,
    AGC_VEC_UPRUPT,
    AGC_VEC_DOWNRUPT,
    AGC_VEC_RADARRUPT,
    AGC_VEC_RUPT10
};

/* Virtual AGC rope bank mapping order (36 banks):
 * File bank slots 0..35 map to hardware banks: 2, 3, 0, 1, 4, 5, ..., 35
 * (the 64K-word extension simply goes on to 63)
 */
static int vagc_slot_to_hw_bank(int slot) {
    if (slot == 0) return 2;
    if (slot == 1) return 3;
    if (slot == 2) return 0;
    if (slot == 3) return 1;
    return slot;
}

void agc_cpu_init(agc_cpu_t *cpu) {
    memset(cpu, 0, sizeof(*cpu));
    cpu->enable_timers = true;
    cpu->enable_downrupt = false;
    cpu->halt_on_self_loop = false;
    agc_cpu_reset(cpu);
}

void agc_cpu_set_ext64(agc_cpu_t *cpu, bool on) {
    cpu->ext64 = on;
}

bool agc_image_is_ext64(const uint8_t *data, size_t size) {
    static const uint8_t k_magic[5] = { 0x89u, 'A', 'G', 'X', AGC_X64_VERSION };
    return data && size > AGC_X64_HEADER && memcmp(data, k_magic, sizeof k_magic) == 0;
}

void agc_cpu_reset(agc_cpu_t *cpu) {
    memset(cpu->erasable, 0, sizeof(cpu->erasable));
    memset(cpu->channels, 0, sizeof(cpu->channels));
    /* Input channel 032 bit 13 (PRO key) is active-low: 1 = released */
    cpu->channels[AGC_CH_IN32] = 020000u;

    cpu->A = 0;
    cpu->L = 0;
    cpu->Q = 0;
    cpu->erasable[0][AGC_REG_Z] = AGC_VEC_GOJAM; /* Start at 04000 */
    cpu->erasable[0][AGC_REG_EB] = 0;
    cpu->erasable[0][AGC_REG_FB] = 0;
    cpu->erasable[0][AGC_REG_BB] = 0;

    cpu->extend = false;
    cpu->inhint = true;  /* Block II GOJAM starts with interrupts inhibited until RELINT */
    cpu->in_interrupt = false;
    cpu->index_valid = false;
    cpu->index_val = 0;
    cpu->pending_relint = false;
    cpu->extra_delay = false;
    cpu->irq_pending = 0;

    cpu->mct_cycles = 0;
    cpu->instr_count = 0;
    cpu->scaler_mct = 0;
    cpu->t6_mct = 0;
    cpu->downrupt_mct = 0;

    cpu->halted = false;
    cpu->exit_code = 0;
    cpu->last_pc = 0;
    cpu->same_pc_streak = 0;
}

void agc_cpu_set_io(agc_cpu_t *cpu, agc_io_read_fn rfn, agc_io_write_fn wfn, void *user) {
    cpu->io_read = rfn;
    cpu->io_write = wfn;
    cpu->io_user = user;
}

static uint16_t eb_mask(const agc_cpu_t *cpu) {
    return cpu->ext64 ? AGC_X64_EB_MASK : AGC_EB_MASK;
}

uint16_t agc_get_eb(const agc_cpu_t *cpu) {
    return (uint16_t)(cpu->erasable[0][AGC_REG_EB] & eb_mask(cpu));
}

/* Erasable bank behind the 1400..1777 window (EB always holds masked bits) */
static int switched_erasable_bank(const agc_cpu_t *cpu) {
    uint16_t eb = cpu->erasable[0][AGC_REG_EB];
    return (int)(((eb >> 8) & 077u) | ((eb & 3u) << 6));
}

uint16_t agc_get_fb(const agc_cpu_t *cpu) {
    return (uint16_t)(cpu->erasable[0][AGC_REG_FB] & 076000u);
}

uint16_t agc_get_z(const agc_cpu_t *cpu) {
    return (uint16_t)(cpu->erasable[0][AGC_REG_Z] & 07777u);
}

uint16_t agc_get_bb(const agc_cpu_t *cpu) {
    uint16_t fb = agc_get_fb(cpu);
    uint16_t eb = (uint16_t)((agc_get_eb(cpu) >> 8) & 07u);
    return (uint16_t)(fb | eb);
}

int agc_get_superbank(const agc_cpu_t *cpu) {
    return (cpu->channels[AGC_CH_SUPERBNK] & 0100u) ? 1 : 0;
}

static void sync_banks_from_eb(agc_cpu_t *cpu, uint16_t eb_val) {
    uint16_t eb = (uint16_t)(eb_val & eb_mask(cpu));
    cpu->erasable[0][AGC_REG_EB] = eb;
    cpu->erasable[0][AGC_REG_BB] = (uint16_t)((cpu->erasable[0][AGC_REG_FB] & 076000u) | ((eb >> 8) & 07u));
}

static void sync_banks_from_fb(agc_cpu_t *cpu, uint16_t fb_val) {
    uint16_t fb = (uint16_t)(fb_val & 076000u);
    cpu->erasable[0][AGC_REG_FB] = fb;
    cpu->erasable[0][AGC_REG_BB] = (uint16_t)(fb | ((cpu->erasable[0][AGC_REG_EB] >> 8) & 07u));
}

static void sync_banks_from_bb(agc_cpu_t *cpu, uint16_t bb_val) {
    uint16_t fb = (uint16_t)(bb_val & 076000u);
    uint16_t eb = (uint16_t)((bb_val & 07u) << 8);
    cpu->erasable[0][AGC_REG_FB] = fb;
    cpu->erasable[0][AGC_REG_EB] = eb;
    cpu->erasable[0][AGC_REG_BB] = (uint16_t)(fb | (bb_val & 07u));
}

static int resolve_fixed_bank(const agc_cpu_t *cpu, uint16_t addr) {
    if (addr >= 04000u && addr <= 05777u) return 2;
    if (addr >= 06000u && addr <= 07777u) return 3;
    /* Switched fixed 02000..03777 */
    int fb = (int)((cpu->erasable[0][AGC_REG_FB] >> 10) & 037u);
    if (fb >= 030 && agc_get_superbank(cpu)) {
        if (cpu->ext64) {
            /* FEB 4..7 map 030..037 -> 040..047, 050..057, 060..067, 070..077 */
            fb += (int)(((cpu->channels[AGC_CH_SUPERBNK] >> 4) & 3u) + 1u) * 8;
        } else if (fb <= 033) {
            fb += 8; /* Superbank maps 030..033 -> 040..043 (banks 32..35) */
        }
    }
    return fb;
}

static int fixed_bank_count(const agc_cpu_t *cpu) {
    return cpu->ext64 ? AGC_X64_FIXED_BANKS : AGC_FIXED_BANKS;
}

uint16_t agc_fixed_get(const agc_cpu_t *cpu, int bank, uint16_t offset) {
    if (bank < 0 || bank >= fixed_bank_count(cpu)) return 0;
    return (uint16_t)(cpu->fixed[bank][offset & 01777u] & AGC_WORD_MASK);
}

void agc_fixed_set(agc_cpu_t *cpu, int bank, uint16_t offset, uint16_t val) {
    if (bank < 0 || bank >= fixed_bank_count(cpu)) return;
    cpu->fixed[bank][offset & 01777u] = (uint16_t)(val & AGC_WORD_MASK);
}

/* Read 16-bit raw value if central register A/L/Q, otherwise 15-bit sign-extended */
static uint16_t mem_read_raw16(const agc_cpu_t *cpu, uint16_t addr) {
    addr &= 07777u;
    if (addr < 02000u) {
        int bank;
        uint16_t off = (uint16_t)(addr & 0377u);
        if (addr < 01400u) {
            bank = (int)(addr >> 8);
        } else {
            bank = switched_erasable_bank(cpu);
        }
        if (bank == 0) {
            switch (off) {
                case AGC_REG_A:    return (uint16_t)(cpu->A & AGC_A_MASK);
                case AGC_REG_L:    return (uint16_t)(cpu->L & AGC_A_MASK);
                case AGC_REG_Q:    return (uint16_t)(cpu->Q & AGC_A_MASK);
                case AGC_REG_EB:   return agc_sign_ext16(agc_get_eb(cpu));
                case AGC_REG_FB:   return agc_sign_ext16(agc_get_fb(cpu));
                case AGC_REG_Z:    return agc_sign_ext16(agc_get_z(cpu));
                case AGC_REG_BB:   return agc_sign_ext16(agc_get_bb(cpu));
                case AGC_REG_ZERO: return 0;
                default: break;
            }
        }
        return agc_sign_ext16(cpu->erasable[bank][off]);
    } else {
        int fbank = resolve_fixed_bank(cpu, addr);
        return agc_sign_ext16(cpu->fixed[fbank][addr & 01777u]);
    }
}

uint16_t agc_mem_read(const agc_cpu_t *cpu, uint16_t addr) {
    addr &= 07777u;
    if (addr == AGC_REG_A) return agc_overflow_correct(cpu->A);
    if (addr == AGC_REG_L) return agc_overflow_correct(cpu->L);
    if (addr == AGC_REG_Q) return agc_overflow_correct(cpu->Q);
    if (addr == AGC_REG_ZERO) return 0;
    return (uint16_t)(mem_read_raw16(cpu, addr) & AGC_WORD_MASK);
}

static void mem_write_raw16(agc_cpu_t *cpu, uint16_t addr, uint16_t val16) {
    addr &= 07777u;
    if (addr >= 02000u) {
        /* Fixed memory (Core Rope) is read-only */
        return;
    }
    int bank;
    uint16_t off = (uint16_t)(addr & 0377u);
    if (addr < 01400u) {
        bank = (int)(addr >> 8);
    } else {
        bank = switched_erasable_bank(cpu);
    }

    uint16_t w15 = agc_overflow_correct(val16);
    if (bank == 0) {
        switch (off) {
            case AGC_REG_A:
                cpu->A = (uint16_t)(val16 & AGC_A_MASK);
                cpu->erasable[0][AGC_REG_A] = w15;
                return;
            case AGC_REG_L:
                cpu->L = agc_sign_ext16(w15);
                cpu->erasable[0][AGC_REG_L] = w15;
                return;
            case AGC_REG_Q:
                cpu->Q = (uint16_t)(val16 & AGC_A_MASK);
                cpu->erasable[0][AGC_REG_Q] = w15;
                return;
            case AGC_REG_EB:
                sync_banks_from_eb(cpu, w15);
                return;
            case AGC_REG_FB:
                sync_banks_from_fb(cpu, w15);
                return;
            case AGC_REG_Z:
                cpu->erasable[0][AGC_REG_Z] = (uint16_t)(w15 & 07777u);
                return;
            case AGC_REG_BB:
                sync_banks_from_bb(cpu, w15);
                return;
            case AGC_REG_ZERO:
                return; /* Hardwired zero */
            case AGC_REG_CYR:
                /* 15-bit rotate right by 1 */
                cpu->erasable[0][AGC_REG_CYR] =
                    (uint16_t)(((w15 >> 1) & 037777u) | ((w15 & 1u) << 14));
                return;
            case AGC_REG_SR:
                /* 15-bit arithmetic shift right by 1 */
                cpu->erasable[0][AGC_REG_SR] =
                    (uint16_t)(((w15 >> 1) & 037777u) | (w15 & 040000u));
                return;
            case AGC_REG_CYL:
                /* 15-bit rotate left by 1 */
                cpu->erasable[0][AGC_REG_CYL] =
                    (uint16_t)(((w15 << 1) & 077776u) | ((w15 >> 14) & 1u));
                return;
            case AGC_REG_EDOP:
                /* Shift right by 7 bits, zero-fill upper bits */
                cpu->erasable[0][AGC_REG_EDOP] = (uint16_t)((w15 >> 7) & 0177u);
                return;
            default:
                break;
        }
    }
    cpu->erasable[bank][off] = w15;
}

void agc_mem_write(agc_cpu_t *cpu, uint16_t addr, uint16_t val) {
    mem_write_raw16(cpu, addr, agc_sign_ext16(val & AGC_WORD_MASK));
}

static uint16_t io_read_channel(agc_cpu_t *cpu, uint16_t ch) {
    ch &= 0777u;
    if (ch == AGC_CH_L) return agc_overflow_correct(cpu->L);
    if (ch == AGC_CH_Q) return agc_overflow_correct(cpu->Q);
    if (cpu->io_read) {
        return (uint16_t)(cpu->io_read(cpu, ch, cpu->io_user) & AGC_WORD_MASK);
    }
    return (uint16_t)(cpu->channels[ch] & AGC_WORD_MASK);
}

static void io_write_channel(agc_cpu_t *cpu, uint16_t ch, uint16_t val) {
    ch &= 0777u;
    val &= AGC_WORD_MASK;
    if (ch == AGC_CH_L) {
        mem_write_raw16(cpu, AGC_REG_L, agc_sign_ext16(val));
        return;
    }
    if (ch == AGC_CH_Q) {
        mem_write_raw16(cpu, AGC_REG_Q, agc_sign_ext16(val));
        return;
    }
    cpu->channels[ch] = val;
    if (ch == AGC_CH_EMU_HALT) {
        cpu->halted = true;
        cpu->exit_code = (int)(val & 0377u);
    }
    if (cpu->io_write) {
        cpu->io_write(cpu, ch, val, cpu->io_user);
    }
}

void agc_raise_irq(agc_cpu_t *cpu, int irq_id) {
    if (irq_id >= 0 && irq_id < AGC_IRQ_COUNT) {
        cpu->irq_pending |= (uint16_t)(1u << irq_id);
    }
}

/* Increment a 14-bit unsigned/positive AGC counter (TIME1/3/4/5) */
static bool inc_timer_counter(agc_cpu_t *cpu, uint16_t reg_addr) {
    uint16_t v = (uint16_t)(cpu->erasable[0][reg_addr] & AGC_WORD_MASK);
    if (v == 037777u) {
        cpu->erasable[0][reg_addr] = 000000u;
        return true; /* positive overflow */
    }
    if (v == 077777u) {
        cpu->erasable[0][reg_addr] = 000001u;
        return false;
    }
    cpu->erasable[0][reg_addr] = (uint16_t)((v + 1u) & AGC_WORD_MASK);
    return false;
}

static void advance_timers(agc_cpu_t *cpu, int mct) {
    cpu->mct_cycles += (uint64_t)mct;

    if (cpu->enable_timers) {
        /* 10 ms = ~854 MCT (1 MCT = 11.72 us) */
        cpu->scaler_mct += (uint32_t)mct;
        if (cpu->scaler_mct >= 854u) {
            cpu->scaler_mct -= 854u;
            if (inc_timer_counter(cpu, AGC_REG_TIME1)) {
                inc_timer_counter(cpu, AGC_REG_TIME2);
            }
            if (inc_timer_counter(cpu, AGC_REG_TIME3)) {
                agc_raise_irq(cpu, AGC_IRQ_T3RUPT);
            }
            if (inc_timer_counter(cpu, AGC_REG_TIME4)) {
                agc_raise_irq(cpu, AGC_IRQ_T4RUPT);
            }
            if (inc_timer_counter(cpu, AGC_REG_TIME5)) {
                agc_raise_irq(cpu, AGC_IRQ_T5RUPT);
            }
        }
    }

    if (cpu->enable_downrupt) {
        /* Periodic telemetry downlink ready interrupt (~20 ms = 1707 MCT) */
        cpu->downrupt_mct += (uint32_t)mct;
        if (cpu->downrupt_mct >= 1707u) {
            cpu->downrupt_mct -= 1707u;
            agc_raise_irq(cpu, AGC_IRQ_DOWNRUPT);
        }
    }
}

static bool service_pending_irq(agc_cpu_t *cpu) {
    if (cpu->inhint || cpu->in_interrupt || cpu->extend ||
        cpu->index_valid || cpu->extra_delay || cpu->irq_pending == 0) {
        return false;
    }
    /* Block II also inhibits interrupts while A has overflow */
    if (agc_overflow_state(cpu->A) != 0) {
        return false;
    }
    for (int i = 0; i < AGC_IRQ_COUNT; i++) {
        if (cpu->irq_pending & (uint16_t)(1u << i)) {
            cpu->irq_pending &= (uint16_t)~(1u << i);
            cpu->in_interrupt = true;
            uint16_t z = agc_get_z(cpu);
            cpu->erasable[0][AGC_REG_ZRUPT] = z;
            cpu->erasable[0][AGC_REG_BRUPT] = agc_mem_read(cpu, z);
            cpu->erasable[0][AGC_REG_Z] = k_irq_vectors[i];
            return true;
        }
    }
    return false;
}

static bool is_zero16(uint16_t a16) {
    a16 &= AGC_A_MASK;
    return (a16 == 0000000u || a16 == 0177777u);
}

static bool is_neg16(uint16_t a16) {
    /* Bit 15 is the true sign bit of 16-bit A */
    return (a16 & 0100000u) != 0;
}

int agc_cpu_step(agc_cpu_t *cpu) {
    if (cpu->halted) return 0;

    if (cpu->pending_relint) {
        cpu->inhint = false;
        cpu->pending_relint = false;
    }

    /* Check interrupts before fetching next instruction */
    if (service_pending_irq(cpu)) {
        advance_timers(cpu, 2);
        return 2;
    }

    cpu->extra_delay = false;

    uint16_t pc = agc_get_z(cpu);
    uint16_t word = agc_mem_read(cpu, pc);
    uint16_t next_z = (uint16_t)((pc + 1u) & 07777u);
    cpu->erasable[0][AGC_REG_Z] = next_z;

    /* Apply pending INDEX value */
    bool was_indexed = cpu->index_valid;
    if (was_indexed) {
        word = agc_add15(word, cpu->index_val);
        cpu->index_valid = false;
        cpu->index_val = 0;
    }

    bool ext = cpu->extend;
    cpu->extend = false;

    uint16_t op = (uint16_t)((word >> 12) & 07u);
    uint16_t qc = (uint16_t)((word >> 10) & 03u);
    uint16_t addr12 = (uint16_t)(word & 07777u);
    uint16_t addr10 = (uint16_t)(word & 01777u);
    int mct = 2;

    if (!ext) {
        /* ==================== BASIC INSTRUCTIONS ==================== */
        switch (op) {
            case 0: /* TC K / RELINT / INHINT / EXTEND */
                if (word == AGC_OP_RETURN) {
                    /* RETURN (TC Q = 00002): jump directly to Q without overwriting Q */
                    cpu->erasable[0][AGC_REG_Z] = (uint16_t)(agc_overflow_correct(cpu->Q) & 07777u);
                    mct = 1;
                } else if (word == AGC_OP_RELINT) {
                    cpu->pending_relint = true;
                    mct = 1;
                } else if (word == AGC_OP_INHINT) {
                    cpu->inhint = true;
                    mct = 1;
                } else if (word == AGC_OP_EXTEND) {
                    cpu->extend = true;
                    cpu->extra_delay = true;
                    mct = 1;
                } else {
                    /* TC K: Q = Z, Z = K */
                    cpu->Q = agc_sign_ext16(next_z);
                    cpu->erasable[0][AGC_REG_Q] = next_z;
                    cpu->erasable[0][AGC_REG_Z] = addr12;
                    mct = 1;
                }
                break;

            case 1:
                if (qc == 0) {
                    /* CCS E: Count, Compare, and Skip */
                    uint16_t val = agc_mem_read(cpu, addr10);
                    uint16_t dabs;
                    int skip;
                    if (val == AGC_POS_ZERO) {
                        dabs = AGC_POS_ZERO;
                        skip = 1;
                    } else if (val == AGC_NEG_ZERO) {
                        dabs = AGC_POS_ZERO;
                        skip = 3;
                    } else if ((val & AGC_SIGN_BIT) == 0) {
                        /* > +0 */
                        dabs = (uint16_t)(val - 1u);
                        skip = 0;
                    } else {
                        /* < -0 */
                        uint16_t mag = (uint16_t)((~val) & AGC_MAG_MASK);
                        dabs = (mag > 0) ? (uint16_t)(mag - 1u) : 0;
                        skip = 2;
                    }
                    cpu->A = agc_sign_ext16(dabs);
                    cpu->erasable[0][AGC_REG_A] = dabs;
                    cpu->erasable[0][AGC_REG_Z] = (uint16_t)((next_z + (uint16_t)skip) & 07777u);
                    mct = 2;
                } else {
                    /* TCF K: Transfer Control to Fixed (Q unchanged) */
                    cpu->erasable[0][AGC_REG_Z] = addr12;
                    mct = 1;
                }
                break;

            case 2:
                if (qc == 0) {
                    /* DAS E: Double Add to Storage (c(E-1), c(E)) += (A, L) */
                    uint16_t e_lo = addr10;
                    uint16_t e_hi = (uint16_t)((addr10 - 1u) & 01777u);
                    uint16_t m_lo = agc_mem_read(cpu, e_lo);
                    uint16_t m_hi = agc_mem_read(cpu, e_hi);

                    uint16_t sum_lo = agc_add16(agc_sign_ext16(m_lo), agc_sign_ext16(agc_overflow_correct(cpu->L)));
                    int carry = agc_overflow_state(sum_lo);
                    uint16_t res_lo = agc_overflow_correct(sum_lo);

                    uint16_t sum_hi = agc_add16(agc_sign_ext16(m_hi), cpu->A);
                    if (carry > 0) {
                        sum_hi = agc_add16(sum_hi, 0000001u);
                    } else if (carry < 0) {
                        sum_hi = agc_add16(sum_hi, 0177776u); /* -1 */
                    }
                    int hi_ovf = agc_overflow_state(sum_hi);
                    uint16_t res_hi = agc_overflow_correct(sum_hi);

                    agc_mem_write(cpu, e_lo, res_lo);
                    agc_mem_write(cpu, e_hi, res_hi);

                    if (hi_ovf > 0) cpu->A = 0000001u;
                    else if (hi_ovf < 0) cpu->A = 0177776u;
                    else cpu->A = 0000000u;
                    cpu->erasable[0][AGC_REG_A] = agc_overflow_correct(cpu->A);
                    cpu->L = 0000000u;
                    cpu->erasable[0][AGC_REG_L] = 0;
                    mct = 3;
                } else if (qc == 1) {
                    /* LXCH E: Exchange L and c(E) */
                    uint16_t old_e = agc_mem_read(cpu, addr10);
                    uint16_t old_l = agc_overflow_correct(cpu->L);
                    agc_mem_write(cpu, addr10, old_l);
                    cpu->L = agc_sign_ext16(old_e);
                    cpu->erasable[0][AGC_REG_L] = old_e;
                    mct = 2;
                } else if (qc == 2) {
                    /* INCR E: c(E) = c(E) + 1 (1's comp; -0 -> +1) */
                    uint16_t val = agc_mem_read(cpu, addr10);
                    uint16_t res = agc_add15(val, 000001u);
                    agc_mem_write(cpu, addr10, res);
                    mct = 2;
                } else {
                    /* ADS E: c(E) = A = A + c(E) */
                    uint16_t sum = agc_add16(cpu->A, mem_read_raw16(cpu, addr10));
                    cpu->A = sum;
                    cpu->erasable[0][AGC_REG_A] = agc_overflow_correct(sum);
                    mem_write_raw16(cpu, addr10, sum);
                    mct = 2;
                }
                break;

            case 3: {
                /* CA K: Clear and Add */
                uint16_t v = mem_read_raw16(cpu, addr12);
                cpu->A = v;
                cpu->erasable[0][AGC_REG_A] = agc_overflow_correct(v);
                mct = 2;
                break;
            }

            case 4: {
                /* CS K: Clear and Subtract (1's complement) */
                uint16_t v = (uint16_t)((~mem_read_raw16(cpu, addr12)) & AGC_A_MASK);
                cpu->A = v;
                cpu->erasable[0][AGC_REG_A] = agc_overflow_correct(v);
                mct = 2;
                break;
            }

            case 5:
                if (qc == 0) {
                    if (word == AGC_OP_RESUME && !was_indexed) {
                        /* RESUME (INDEX 0017): Return from interrupt */
                        cpu->in_interrupt = false;
                        uint16_t zrupt = (uint16_t)(cpu->erasable[0][AGC_REG_ZRUPT] & 07777u);
                        cpu->erasable[0][AGC_REG_Z] = zrupt;
                        cpu->extra_delay = true;
                        mct = 2;
                    } else {
                        /* INDEX E: Add c(E) to next instruction */
                        cpu->index_val = agc_mem_read(cpu, addr10);
                        cpu->index_valid = true;
                        cpu->extra_delay = true;
                        mct = 2;
                    }
                } else if (qc == 1) {
                    /* DXCH E: Double Exchange (A, L) with (c(E-1), c(E)) */
                    uint16_t e_lo = addr10;
                    uint16_t e_hi = (uint16_t)((addr10 - 1u) & 01777u);
                    uint16_t old_a = agc_overflow_correct(cpu->A);
                    uint16_t old_l = agc_overflow_correct(cpu->L);
                    uint16_t new_hi = agc_mem_read(cpu, e_hi);
                    uint16_t new_lo = agc_mem_read(cpu, e_lo);
                    agc_mem_write(cpu, e_hi, old_a);
                    agc_mem_write(cpu, e_lo, old_l);
                    cpu->A = agc_sign_ext16(new_hi);
                    cpu->erasable[0][AGC_REG_A] = new_hi;
                    cpu->L = agc_sign_ext16(new_lo);
                    cpu->erasable[0][AGC_REG_L] = new_lo;
                    mct = 3;
                } else if (qc == 2) {
                    /* TS E: Transfer to Storage (skip +1 and set A=+/-1 on overflow) */
                    int ovf = agc_overflow_state(cpu->A);
                    uint16_t corr = agc_overflow_correct(cpu->A);
                    agc_mem_write(cpu, addr10, corr);
                    if (ovf != 0) {
                        cpu->A = (ovf > 0) ? 0000001u : 0177776u;
                        cpu->erasable[0][AGC_REG_A] = agc_overflow_correct(cpu->A);
                        cpu->erasable[0][AGC_REG_Z] = (uint16_t)((next_z + 1u) & 07777u);
                    }
                    mct = 2;
                } else {
                    /* XCH E: Exchange A and c(E) */
                    uint16_t old_a = agc_overflow_correct(cpu->A);
                    uint16_t old_e = agc_mem_read(cpu, addr10);
                    agc_mem_write(cpu, addr10, old_a);
                    cpu->A = agc_sign_ext16(old_e);
                    cpu->erasable[0][AGC_REG_A] = old_e;
                    mct = 2;
                }
                break;

            case 6: {
                /* AD K: Add c(K) to A */
                uint16_t sum = agc_add16(cpu->A, mem_read_raw16(cpu, addr12));
                cpu->A = sum;
                cpu->erasable[0][AGC_REG_A] = agc_overflow_correct(sum);
                mct = 2;
                break;
            }

            case 7: {
                /* MASK K: Bitwise AND A with c(K) */
                uint16_t res = (uint16_t)(agc_overflow_correct(cpu->A) & agc_mem_read(cpu, addr12));
                cpu->A = agc_sign_ext16(res);
                cpu->erasable[0][AGC_REG_A] = res;
                mct = 2;
                break;
            }
        }
    } else {
        /* ==================== EXTRACODE INSTRUCTIONS ==================== */
        switch (op) {
            case 0: {
                uint16_t pc_sub = (uint16_t)((word >> 9) & 07u);
                uint16_t kc = (uint16_t)(word & 0777u);
                uint16_t a15 = agc_overflow_correct(cpu->A);
                switch (pc_sub) {
                    case 0: { /* READ KC */
                        uint16_t v = io_read_channel(cpu, kc);
                        cpu->A = agc_sign_ext16(v);
                        cpu->erasable[0][AGC_REG_A] = v;
                        break;
                    }
                    case 1: /* WRITE KC */
                        io_write_channel(cpu, kc, a15);
                        break;
                    case 2: { /* RAND KC */
                        uint16_t v = (uint16_t)(a15 & io_read_channel(cpu, kc));
                        cpu->A = agc_sign_ext16(v);
                        cpu->erasable[0][AGC_REG_A] = v;
                        break;
                    }
                    case 3: { /* WAND KC */
                        uint16_t v = (uint16_t)(a15 & io_read_channel(cpu, kc));
                        io_write_channel(cpu, kc, v);
                        cpu->A = agc_sign_ext16(v);
                        cpu->erasable[0][AGC_REG_A] = v;
                        break;
                    }
                    case 4: { /* ROR KC */
                        uint16_t v = (uint16_t)(a15 | io_read_channel(cpu, kc));
                        cpu->A = agc_sign_ext16(v);
                        cpu->erasable[0][AGC_REG_A] = v;
                        break;
                    }
                    case 5: { /* WOR KC */
                        uint16_t v = (uint16_t)(a15 | io_read_channel(cpu, kc));
                        io_write_channel(cpu, kc, v);
                        cpu->A = agc_sign_ext16(v);
                        cpu->erasable[0][AGC_REG_A] = v;
                        break;
                    }
                    case 6: { /* RXOR KC */
                        uint16_t v = (uint16_t)(a15 ^ io_read_channel(cpu, kc));
                        cpu->A = agc_sign_ext16(v);
                        cpu->erasable[0][AGC_REG_A] = v;
                        break;
                    }
                    case 7: /* EDRUPT K */
                        cpu->inhint = true;
                        cpu->erasable[0][AGC_REG_ZRUPT] = next_z;
                        break;
                }
                mct = 2;
                break;
            }

            case 1:
                if (qc == 0) {
                    /* DV E: Divide 29-bit signed (A, L) by 15-bit c(E) */
                    uint16_t a15 = agc_overflow_correct(cpu->A);
                    uint16_t l15 = agc_overflow_correct(cpu->L);
                    uint16_t d15 = agc_mem_read(cpu, addr10);

                    int32_t va = agc_word15_to_int(a15);
                    int32_t vl = agc_word15_to_int(l15);
                    int32_t vd = agc_word15_to_int(d15);

                    int64_t dividend = ((int64_t)va * 16384LL) + (int64_t)vl;
                    bool neg_num = (dividend < 0) || (dividend == 0 && (a15 & AGC_SIGN_BIT));
                    bool neg_den = (vd < 0) || (vd == 0 && (d15 & AGC_SIGN_BIT));

                    if (vd != 0) {
                        int64_t abs_num = dividend < 0 ? -dividend : dividend;
                        int64_t abs_den = vd < 0 ? -(int64_t)vd : (int64_t)vd;
                        int64_t q = (abs_den > 0) ? (abs_num / abs_den) : 16383;
                        int64_t r = (abs_den > 0) ? (abs_num % abs_den) : 0;
                        if (q > 16383) q = 16383;
                        bool q_neg = (neg_num ^ neg_den);
                        uint16_t q15 = q_neg ? (uint16_t)((~(uint16_t)q) & AGC_WORD_MASK)
                                             : (uint16_t)(q & AGC_MAG_MASK);
                        uint16_t r15 = neg_num ? (uint16_t)((~(uint16_t)r) & AGC_WORD_MASK)
                                               : (uint16_t)(r & AGC_MAG_MASK);
                        cpu->A = agc_sign_ext16(q15);
                        cpu->erasable[0][AGC_REG_A] = q15;
                        cpu->L = agc_sign_ext16(r15);
                        cpu->erasable[0][AGC_REG_L] = r15;
                    } else {
                        /* Division by zero yields max magnitude */
                        uint16_t q15 = (neg_num ^ neg_den) ? 040000u : 037777u;
                        cpu->A = agc_sign_ext16(q15);
                        cpu->erasable[0][AGC_REG_A] = q15;
                        cpu->L = 0;
                        cpu->erasable[0][AGC_REG_L] = 0;
                    }
                    mct = 6;
                } else {
                    /* BZF K: Branch on Zero (+0 or -0) to Fixed */
                    if (is_zero16(cpu->A)) {
                        cpu->erasable[0][AGC_REG_Z] = addr12;
                        mct = 1;
                    } else {
                        mct = 2;
                    }
                }
                break;

            case 2:
                if (qc == 0) {
                    /* MSU E: Modular Subtract (2's complement difference modulo 2^15) */
                    uint16_t a15 = agc_overflow_correct(cpu->A);
                    uint16_t e15 = agc_mem_read(cpu, addr10);
                    uint16_t diff = (uint16_t)((a15 - e15) & AGC_WORD_MASK);
                    /* Convert 2's complement negative to 1's complement (-1) */
                    if (diff & AGC_SIGN_BIT) {
                        diff = (uint16_t)((diff - 1u) & AGC_WORD_MASK);
                    }
                    cpu->A = agc_sign_ext16(diff);
                    cpu->erasable[0][AGC_REG_A] = diff;
                    mct = 2;
                } else if (qc == 1) {
                    /* QXCH E: Exchange Q and c(E) */
                    uint16_t old_q = agc_overflow_correct(cpu->Q);
                    uint16_t old_e = agc_mem_read(cpu, addr10);
                    agc_mem_write(cpu, addr10, old_q);
                    cpu->Q = agc_sign_ext16(old_e);
                    cpu->erasable[0][AGC_REG_Q] = old_e;
                    mct = 2;
                } else if (qc == 2) {
                    /* AUG E: Augment c(E) away from zero (+1 if >= +0, -1 if <= -0) */
                    uint16_t val = agc_mem_read(cpu, addr10);
                    uint16_t res;
                    if ((val & AGC_SIGN_BIT) == 0) {
                        res = (uint16_t)((val + 1u) & AGC_WORD_MASK);
                    } else {
                        res = (uint16_t)((val - 1u) & AGC_WORD_MASK);
                    }
                    agc_mem_write(cpu, addr10, res);
                    mct = 2;
                } else {
                    /* DIM E: Diminish c(E) toward zero (+0/-0 unchanged) */
                    uint16_t val = agc_mem_read(cpu, addr10);
                    uint16_t res = val;
                    if (val != AGC_POS_ZERO && val != AGC_NEG_ZERO) {
                        if ((val & AGC_SIGN_BIT) == 0) {
                            res = (uint16_t)(val - 1u);
                        } else {
                            res = (uint16_t)((val + 1u) & AGC_WORD_MASK);
                        }
                    }
                    agc_mem_write(cpu, addr10, res);
                    mct = 2;
                }
                break;

            case 3: {
                /* DCA K: Double Clear and Add (A = c(K-1), L = c(K)) */
                uint16_t k_lo = addr12;
                uint16_t k_hi = (uint16_t)((addr12 - 1u) & 07777u);
                uint16_t hi = agc_mem_read(cpu, k_hi);
                uint16_t lo = agc_mem_read(cpu, k_lo);
                cpu->A = agc_sign_ext16(hi);
                cpu->erasable[0][AGC_REG_A] = hi;
                cpu->L = agc_sign_ext16(lo);
                cpu->erasable[0][AGC_REG_L] = lo;
                mct = 3;
                break;
            }

            case 4: {
                /* DCS K: Double Clear and Subtract (A = ~c(K-1), L = ~c(K)) */
                uint16_t k_lo = addr12;
                uint16_t k_hi = (uint16_t)((addr12 - 1u) & 07777u);
                uint16_t hi = (uint16_t)((~agc_mem_read(cpu, k_hi)) & AGC_WORD_MASK);
                uint16_t lo = (uint16_t)((~agc_mem_read(cpu, k_lo)) & AGC_WORD_MASK);
                cpu->A = agc_sign_ext16(hi);
                cpu->erasable[0][AGC_REG_A] = hi;
                cpu->L = agc_sign_ext16(lo);
                cpu->erasable[0][AGC_REG_L] = lo;
                mct = 3;
                break;
            }

            case 5:
                /* Extracode INDEX K: Index ANY 12-bit address and KEEP EXTEND set! */
                cpu->index_val = agc_mem_read(cpu, addr12);
                cpu->index_valid = true;
                cpu->extend = true;
                cpu->extra_delay = true;
                mct = 2;
                break;

            case 6:
                if (qc == 0) {
                    /* SU E: Subtract c(E) from A (A = A + ~c(E)) */
                    uint16_t neg_e = (uint16_t)((~mem_read_raw16(cpu, addr10)) & AGC_A_MASK);
                    uint16_t sum = agc_add16(cpu->A, neg_e);
                    cpu->A = sum;
                    cpu->erasable[0][AGC_REG_A] = agc_overflow_correct(sum);
                    mct = 2;
                } else {
                    /* BZMF K: Branch on Zero or Minus to Fixed */
                    if (is_zero16(cpu->A) || is_neg16(cpu->A)) {
                        cpu->erasable[0][AGC_REG_Z] = addr12;
                        mct = 1;
                    } else {
                        mct = 2;
                    }
                }
                break;

            case 7: {
                /* MP K: Multiply 15-bit A by 15-bit c(K) -> 29-bit signed (A, L) */
                uint16_t a15 = agc_overflow_correct(cpu->A);
                uint16_t k15 = agc_mem_read(cpu, addr12);
                bool neg_a = (a15 & AGC_SIGN_BIT) != 0;
                bool neg_k = (k15 & AGC_SIGN_BIT) != 0;
                uint32_t mag_a = neg_a ? ((~a15) & AGC_MAG_MASK) : (a15 & AGC_MAG_MASK);
                uint32_t mag_k = neg_k ? ((~k15) & AGC_MAG_MASK) : (k15 & AGC_MAG_MASK);
                uint32_t prod = mag_a * mag_k; /* up to 16383^2 < 2^28 */

                uint16_t hi14 = (uint16_t)((prod >> 14) & AGC_MAG_MASK);
                uint16_t lo14 = (uint16_t)(prod & AGC_MAG_MASK);
                bool neg = (prod == 0) ? (neg_a != neg_k && (a15 == AGC_NEG_ZERO || k15 == AGC_NEG_ZERO))
                                       : (neg_a != neg_k);
                /* Exact Block II rule: if either operand is +0 or -0, sign is XOR only if prod == 0 */
                if (prod == 0) {
                    /* Standard Block II yields +0 unless one operand is -0 and other > +0? Actually +0 is safest */
                    neg = (neg_a != neg_k) && ((a15 == AGC_NEG_ZERO && mag_k > 0) ||
                                               (k15 == AGC_NEG_ZERO && mag_a > 0));
                }
                uint16_t res_a = neg ? (uint16_t)((~hi14) & AGC_WORD_MASK) : hi14;
                uint16_t res_l = neg ? (uint16_t)((~lo14) & AGC_WORD_MASK) : lo14;
                cpu->A = agc_sign_ext16(res_a);
                cpu->erasable[0][AGC_REG_A] = res_a;
                cpu->L = agc_sign_ext16(res_l);
                cpu->erasable[0][AGC_REG_L] = res_l;
                mct = 3;
                break;
            }
        }
    }

    cpu->instr_count++;
    advance_timers(cpu, mct);

    /* Optional self-loop halt detection (e.g. TCF . in batch/stdio mode) */
    if (cpu->halt_on_self_loop && !cpu->halted) {
        uint16_t cur_z = agc_get_z(cpu);
        if (cur_z == pc && cpu->irq_pending == 0) {
            cpu->same_pc_streak++;
            if (cpu->same_pc_streak >= 16u && (cpu->inhint || !cpu->enable_timers)) {
                cpu->halted = true;
            }
        } else {
            cpu->same_pc_streak = 0;
        }
        cpu->last_pc = cur_z;
    }

    return mct;
}

int agc_load_binary(agc_cpu_t *cpu, const uint8_t *data, size_t size,
                    agc_bin_format_t fmt, uint16_t load_addr) {
    if (!cpu || !data || size < 2 || (size & 1u) != 0) {
        return -1;
    }
    if (agc_image_is_ext64(data, size)) {
        /* 64K-word image: header, then flat words from bank 2 */
        if (fmt == AGC_BIN_VAGC || load_addr != 0) return -1;
        agc_cpu_set_ext64(cpu, true);
        data += AGC_X64_HEADER;
        size -= AGC_X64_HEADER;
        fmt = AGC_BIN_FLAT;
    }
    size_t words = size / 2;
    if (words > (size_t)fixed_bank_count(cpu) * AGC_FIXED_BSIZE) return -1;

    if (fmt == AGC_BIN_AUTO && cpu->ext64) fmt = AGC_BIN_FLAT;
    if (fmt == AGC_BIN_AUTO) {
        /* A full 36-bank image (73728 bytes) is a VAGC rope when some word uses bit 15
         * (flat words have only 15 bits), or when every non-zero word has odd parity. */
        if (words == AGC_FIXED_WORDS) {
            bool any_bit15 = false, all_odd = true;
            for (size_t i = 0; i < words && !any_bit15; i++) {
                uint16_t w = (uint16_t)(((uint16_t)data[i * 2] << 8) | data[i * 2 + 1]);
                if (w & 0x8000u) any_bit15 = true;
                if (w != 0u && (w & 1u) != agc_odd_parity(w >> 1)) all_odd = false;
            }
            fmt = (any_bit15 || all_odd) ? AGC_BIN_VAGC : AGC_BIN_FLAT;
        } else {
            fmt = AGC_BIN_FLAT;
        }
    }

    if (fmt == AGC_BIN_VAGC) {
        for (size_t i = 0; i < words; i++) {
            uint16_t raw = (uint16_t)(((uint16_t)data[i * 2] << 8) | data[i * 2 + 1]);
            uint16_t w15 = (uint16_t)((raw >> 1) & AGC_WORD_MASK);
            int slot = (int)(i / AGC_FIXED_BSIZE);
            uint16_t off = (uint16_t)(i % AGC_FIXED_BSIZE);
            cpu->fixed[vagc_slot_to_hw_bank(slot)][off] = w15;
        }
        return (int)words;
    }

    /* AGC_BIN_FLAT:
     * - If size == full 36-bank rope (36864 words), load banks 0..35 sequentially.
     * - Otherwise load starting at load_addr (default 04000 = Bank 2 offset 0, continuing into Bank 3, then Bank 0, 1, 4..).
     */
    if (words == AGC_FIXED_WORDS && load_addr == 0 && !cpu->ext64) {
        for (size_t i = 0; i < words; i++) {
            uint16_t w = (uint16_t)((((uint16_t)data[i * 2] << 8) | data[i * 2 + 1]) & AGC_WORD_MASK);
            cpu->fixed[i / AGC_FIXED_BSIZE][i % AGC_FIXED_BSIZE] = w;
        }
        return (int)words;
    }

    if (load_addr == 0) load_addr = AGC_VEC_GOJAM; /* default 04000 */

    /* Map flat image starting at load_addr into fixed banks (2, 3, 0, 1, 4..35) */
    int cur_slot = 0;
    uint16_t cur_off = 0;
    if (load_addr >= 04000u && load_addr <= 05777u) {
        cur_slot = 0; /* Bank 2 */
        cur_off = (uint16_t)(load_addr - 04000u);
    } else if (load_addr >= 06000u && load_addr <= 07777u) {
        cur_slot = 1; /* Bank 3 */
        cur_off = (uint16_t)(load_addr - 06000u);
    } else if (load_addr >= 02000u && load_addr <= 03777u) {
        cur_slot = 2; /* Bank 0 */
        cur_off = (uint16_t)(load_addr - 02000u);
    } else {
        /* Erasable preload */
        for (size_t i = 0; i < words && (load_addr + i) < 02000u; i++) {
            uint16_t w = (uint16_t)((((uint16_t)data[i * 2] << 8) | data[i * 2 + 1]) & AGC_WORD_MASK);
            agc_mem_write(cpu, (uint16_t)(load_addr + i), w);
        }
        return (int)words;
    }

    size_t loaded = 0;
    for (size_t i = 0; i < words; i++) {
        int hw_bank = vagc_slot_to_hw_bank(cur_slot);
        if (hw_bank >= fixed_bank_count(cpu)) break;
        uint16_t w = (uint16_t)((((uint16_t)data[i * 2] << 8) | data[i * 2 + 1]) & AGC_WORD_MASK);
        cpu->fixed[hw_bank][cur_off] = w;
        loaded++;
        cur_off++;
        if (cur_off >= AGC_FIXED_BSIZE) {
            cur_off = 0;
            cur_slot++;
        }
    }
    return (int)loaded;
}
