#ifndef SGNANO_APPS_LIB_CPU_AGC_DEFS_H
#define SGNANO_APPS_LIB_CPU_AGC_DEFS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* =========================================================================
 * Apollo Guidance Computer (AGC) Block II Architecture Definitions
 * ========================================================================= */

#define AGC_WORD_MASK       077777u     /* 15-bit memory word */
#define AGC_SIGN_BIT        040000u     /* Bit 15 (1-indexed) / Bit 14 (0-indexed) */
#define AGC_MAG_MASK        037777u     /* 14-bit magnitude */
#define AGC_A_MASK          0177777u    /* 16-bit accumulator (S2, S1, 14-bit mag) */
#define AGC_POS_ZERO        000000u
#define AGC_NEG_ZERO        077777u
#define AGC_A_NEG_ZERO      0177777u

/* Memory sizes (Block II) */
#define AGC_ERASABLE_BANKS  8
#define AGC_ERASABLE_BSIZE  0400        /* 256 words per erasable bank */
#define AGC_ERASABLE_WORDS  (AGC_ERASABLE_BANKS * AGC_ERASABLE_BSIZE) /* 2048 words */

#define AGC_FIXED_BANKS     36          /* Banks 00..43 octal (0..35 decimal) */
#define AGC_FIXED_BSIZE     02000       /* 1024 words per fixed bank */
#define AGC_FIXED_WORDS     (AGC_FIXED_BANKS * AGC_FIXED_BSIZE)       /* 36864 words */

/* 64K-word extension (opt-in, never active for ordinary Block II images)
 * - Fixed: channel 7 bits 5-7 (FEB, 0160) select what banks 030..037 mean.
 *   FEB 0..3 = 030..037, 4 = 040..047, 5 = 050..057, 6 = 060..067, 7 = 070..077.
 *   Real hardware wired only FEB 4 with banks 040..043.
 * - Erasable: EB grows from 3 to 8 bits. Bits 9-14 (037400) hold bank bits 0..5
 *   and bits 1-2 (3) hold bank bits 6..7, so EB = (address & 037400) + (address >> 14).
 *   BB still carries only the low 3 bits of EB.
 * - Image: a 16-byte header (see AGC_X64_*) followed by the usual flat words. */
#define AGC_X64_FIXED_BANKS    64
#define AGC_X64_FIXED_WORDS    (AGC_X64_FIXED_BANKS * AGC_FIXED_BSIZE)       /* 65536 */
#define AGC_X64_ERASABLE_BANKS 256
#define AGC_X64_ERASABLE_WORDS (AGC_X64_ERASABLE_BANKS * AGC_ERASABLE_BSIZE) /* 65536 */
#define AGC_X64_EB_MASK        037403u
#define AGC_EB_MASK            003400u
#define AGC_X64_HEADER         16u
#define AGC_X64_VERSION        1u

#define AGC_MAX_CHANNELS    01000       /* 9-bit I/O channel space (000..777 octal) */

/* Memory-mapped Central Registers (Unswitched Erasable Bank 0) */
#define AGC_REG_A           00000
#define AGC_REG_L           00001
#define AGC_REG_Q           00002
#define AGC_REG_EB          00003
#define AGC_REG_FB          00004
#define AGC_REG_Z           00005
#define AGC_REG_BB          00006
#define AGC_REG_ZERO        00007
#define AGC_REG_ARUPT       00010
#define AGC_REG_LRUPT       00011
#define AGC_REG_QRUPT       00012
#define AGC_REG_SAMPTIME1   00013
#define AGC_REG_SAMPTIME2   00014
#define AGC_REG_ZRUPT       00015
#define AGC_REG_BBRUPT      00016
#define AGC_REG_BRUPT       00017

/* Editing Registers */
#define AGC_REG_CYR         00020
#define AGC_REG_SR          00021
#define AGC_REG_CYL         00022
#define AGC_REG_EDOP        00023

/* Counter Registers */
#define AGC_REG_TIME2       00024
#define AGC_REG_TIME1       00025
#define AGC_REG_TIME3       00026
#define AGC_REG_TIME4       00027
#define AGC_REG_TIME5       00030
#define AGC_REG_TIME6       00031

/* Interrupt Vectors (Fixed-Fixed Bank 2) */
#define AGC_VEC_GOJAM       04000
#define AGC_VEC_T6RUPT      04004
#define AGC_VEC_T5RUPT      04010
#define AGC_VEC_T3RUPT      04014
#define AGC_VEC_T4RUPT      04020
#define AGC_VEC_KEYRUPT1    04024
#define AGC_VEC_KEYRUPT2    04030
#define AGC_VEC_UPRUPT      04034
#define AGC_VEC_DOWNRUPT    04040
#define AGC_VEC_RADARRUPT   04044
#define AGC_VEC_RUPT10      04050

/* Interrupt bit indices */
enum {
    AGC_IRQ_T6RUPT    = 0,
    AGC_IRQ_T5RUPT    = 1,
    AGC_IRQ_T3RUPT    = 2,
    AGC_IRQ_T4RUPT    = 3,
    AGC_IRQ_KEYRUPT1  = 4,
    AGC_IRQ_KEYRUPT2  = 5,
    AGC_IRQ_UPRUPT    = 6,
    AGC_IRQ_DOWNRUPT  = 7,
    AGC_IRQ_RADARRUPT = 8,
    AGC_IRQ_RUPT10    = 9,
    AGC_IRQ_COUNT     = 10
};

/* Special Fixed-Word Instructions */
#define AGC_OP_RETURN       000002u     /* TC Q */
#define AGC_OP_RELINT       000003u
#define AGC_OP_INHINT       000004u
#define AGC_OP_EXTEND       000006u
#define AGC_OP_NOOP_E       030000u     /* CA A */
#define AGC_OP_COM          040000u     /* CS A */
#define AGC_OP_RESUME       050017u     /* INDEX 0017 (BRUPT) */
#define AGC_OP_OVSK         054000u     /* TS A */
#define AGC_OP_TCAA         054005u     /* TS Z */
#define AGC_OP_DOUBLE       060000u     /* AD A */

/* Block II I/O Channels (octal) */
#define AGC_CH_L            0001
#define AGC_CH_Q            0002
#define AGC_CH_HISCALAR     0003
#define AGC_CH_LOSCALAR     0004
#define AGC_CH_PYJETS       0005
#define AGC_CH_ROLLJETS     0006
#define AGC_CH_SUPERBNK     0007        /* Bit 7 (0100 octal) = superbank; bits 5-7 = FEB */
#define AGC_CH_DSKY_OUT     0010        /* DSKY 7-segment display relayword */
#define AGC_CH_DSKY_IND     0011        /* DSKY discrete annunciator lights */
#define AGC_CH_OUT12        0012
#define AGC_CH_OUT13        0013        /* Bit 5 (00040) = Downlink word order */
#define AGC_CH_OUT14        0014
#define AGC_CH_DSKY_KEY1    0015        /* DSKY main keyboard 5-bit keycode input */
#define AGC_CH_DSKY_KEY2    0016        /* DSKY nav keyboard / mark input */
#define AGC_CH_IN30         0030
#define AGC_CH_IN31         0031
#define AGC_CH_IN32         0032        /* Bit 13 (020000) = PRO key (active low) */
#define AGC_CH_IN33         0033
#define AGC_CH_TELEM1       0034        /* Downlink Telemetry Word 1 (DNT M1) */
#define AGC_CH_TELEM2       0035        /* Downlink Telemetry Word 2 (DNT M2) */
#define AGC_CH_EMU_HALT     0077        /* Emulator extension: WRITE 077 halts with exit code (A & 0377) */

/* Block II DSKY Channel 015 5-bit Keycodes (octal) */
#define DSKY_KEY_NONE       000
#define DSKY_KEY_1          001
#define DSKY_KEY_2          002
#define DSKY_KEY_3          003
#define DSKY_KEY_4          004
#define DSKY_KEY_5          005
#define DSKY_KEY_6          006
#define DSKY_KEY_7          007
#define DSKY_KEY_8          010
#define DSKY_KEY_9          011
#define DSKY_KEY_0          020
#define DSKY_KEY_VERB       021
#define DSKY_KEY_RSET       022
#define DSKY_KEY_KEYREL     031
#define DSKY_KEY_PLUS       032
#define DSKY_KEY_MINUS      033
#define DSKY_KEY_ENTR       034
#define DSKY_KEY_CLR        036
#define DSKY_KEY_NOUN       037
/* Virtual token for PRO (routed to CH 032 bit 13 active-low, not CH 015) */
#define DSKY_KEY_PRO_VIRT   0100

/* Block II DSKY Channel 010 5-bit Digit Codes (octal) */
#define DSKY_DIG_BLANK      000
#define DSKY_DIG_0          025         /* 21 decimal */
#define DSKY_DIG_1          003         /* 3 decimal */
#define DSKY_DIG_2          031         /* 25 decimal */
#define DSKY_DIG_3          033         /* 27 decimal */
#define DSKY_DIG_4          017         /* 15 decimal (Block II); 027 in Block I */
#define DSKY_DIG_4_B1       027
#define DSKY_DIG_5          036         /* 30 decimal */
#define DSKY_DIG_6          034         /* 28 decimal */
#define DSKY_DIG_7          023         /* 19 decimal */
#define DSKY_DIG_8          035         /* 29 decimal */
#define DSKY_DIG_9          037         /* 31 decimal */

/* Channel 011 DSKY Indicator bits (0-indexed bits matching Block II) */
#define DSKY_IND_COMP_ACTY  000002u
#define DSKY_IND_UPLINK     000004u
#define DSKY_IND_TEMP       000010u
#define DSKY_IND_KEY_REL    000020u
#define DSKY_IND_VN_FLASH   000040u
#define DSKY_IND_OPR_ERR    000100u
#define DSKY_IND_RESTART    000200u

/* Channel 010 Row 12 (014 octal) Discrete Indicator bits */
#define DSKY_R12_UPLINK     000004u
#define DSKY_R12_NO_ATT     000010u
#define DSKY_R12_STBY       000020u
#define DSKY_R12_KEY_REL    000040u
#define DSKY_R12_OPR_ERR    000100u
#define DSKY_R12_TEMP       000200u
#define DSKY_R12_GIMBAL     000400u
#define DSKY_R12_PROG       001000u
#define DSKY_R12_RESTART    002000u
#define DSKY_R12_TRACKER    004000u
#define DSKY_R12_ALT        010000u
#define DSKY_R12_VEL        020000u

/* Binary image formats */
typedef enum {
    AGC_BIN_AUTO = 0,
    AGC_BIN_FLAT = 1,   /* Big-endian 16-bit raw 15-bit words loaded at 04000 (or full 36 banks) */
    AGC_BIN_VAGC = 2    /* Virtual AGC yaYUL rope format: (word15 << 1) | parity, bank order 2,3,0,1,4..35 */
} agc_bin_format_t;

/* 1's complement inline helpers */
static inline uint16_t agc_sign_ext16(uint16_t w15) {
    w15 &= AGC_WORD_MASK;
    return (w15 & AGC_SIGN_BIT) ? (uint16_t)(w15 | 0100000u) : w15;
}

static inline uint16_t agc_overflow_correct(uint16_t a16) {
    return (uint16_t)(((a16 >> 1) & AGC_SIGN_BIT) | (a16 & AGC_MAG_MASK));
}

static inline int agc_overflow_state(uint16_t a16) {
    uint16_t top = (a16 >> 14) & 3u;
    if (top == 1u) return 1;   /* positive overflow */
    if (top == 2u) return -1;  /* negative overflow */
    return 0;
}

static inline uint16_t agc_add16(uint16_t a, uint16_t b) {
    uint32_t s = (uint32_t)(a & AGC_A_MASK) + (uint32_t)(b & AGC_A_MASK);
    if (s & 0200000u) {
        s = (s & AGC_A_MASK) + 1u;
    }
    return (uint16_t)(s & AGC_A_MASK);
}

static inline uint16_t agc_add15(uint16_t a, uint16_t b) {
    uint32_t s = (uint32_t)(a & AGC_WORD_MASK) + (uint32_t)(b & AGC_WORD_MASK);
    if (s & 0100000u) {
        s = (s & AGC_WORD_MASK) + 1u;
    }
    return (uint16_t)(s & AGC_WORD_MASK);
}

static inline int32_t agc_word15_to_int(uint16_t w15) {
    w15 &= AGC_WORD_MASK;
    if (w15 & AGC_SIGN_BIT) {
        return -(int32_t)((~w15) & AGC_MAG_MASK);
    }
    return (int32_t)(w15 & AGC_MAG_MASK);
}

static inline uint16_t agc_int_to_word15(int32_t v) {
    if (v < 0) {
        uint32_t mag = (uint32_t)(-v) & AGC_MAG_MASK;
        return (uint16_t)((~mag) & AGC_WORD_MASK);
    }
    return (uint16_t)((uint32_t)v & AGC_MAG_MASK);
}

static inline uint16_t agc_odd_parity(uint16_t w15) {
    uint16_t x = w15 & AGC_WORD_MASK;
    x ^= x >> 8;
    x ^= x >> 4;
    x ^= x >> 2;
    x ^= x >> 1;
    return (uint16_t)((~x) & 1u);
}



typedef struct agc_cpu agc_cpu_t;

typedef uint16_t (*agc_io_read_fn)(agc_cpu_t *cpu, uint16_t ch, void *user);
typedef void     (*agc_io_write_fn)(agc_cpu_t *cpu, uint16_t ch, uint16_t val, void *user);

struct agc_cpu {
    /* Erasable memory (RAM): 8 banks x 256 words (256 banks with ext64) */
    uint16_t erasable[AGC_X64_ERASABLE_BANKS][AGC_ERASABLE_BSIZE];
    /* Fixed memory (Core Rope ROM): 36 banks x 1024 words (64 banks with ext64) */
    uint16_t fixed[AGC_X64_FIXED_BANKS][AGC_FIXED_BSIZE];
    /* I/O channels (000..777 octal) */
    uint16_t channels[AGC_MAX_CHANNELS];

    /* 16-bit central registers (mirrored at erasable[0][0..2]) */
    uint16_t A;
    uint16_t L;
    uint16_t Q;

    bool     ext64;          /* 64K-word extension enabled (survives reset) */

    /* Control state */
    bool     extend;         /* Extracode latch */
    bool     inhint;         /* Interrupts inhibited */
    bool     in_interrupt;   /* Currently servicing an interrupt */
    bool     index_valid;    /* Next instruction is indexed */
    uint16_t index_val;      /* 15-bit index addend */
    bool     pending_relint; /* Delayed 1-instruction interrupt enable */
    bool     extra_delay;    /* Inhibit interrupt immediately after EXTEND/INDEX/etc. */

    /* Pending interrupt mask (bit i = AGC_IRQ_*) */
    uint16_t irq_pending;

    /* Timing & execution statistics */
    uint64_t mct_cycles;     /* Memory Cycle Times (1 MCT = 11.72 us) */
    uint64_t instr_count;
    uint32_t scaler_mct;     /* Counter for 10 ms (854 MCT) timer ticks */
    uint32_t t6_mct;         /* Counter for TIME6 (1/1600 s) */
    uint32_t downrupt_mct;   /* Counter for periodic DOWNRUPT (20 ms) */

    /* Halt / loop detection */
    bool     halted;
    int      exit_code;
    bool     halt_on_self_loop;
    uint16_t last_pc;
    uint32_t same_pc_streak;
    bool     enable_timers;
    bool     enable_downrupt;

    /* I/O callbacks */
    agc_io_read_fn  io_read;
    agc_io_write_fn io_write;
    void           *io_user;
};

void agc_cpu_init(agc_cpu_t *cpu);
void agc_cpu_reset(agc_cpu_t *cpu);
/* Turn the 64K-word extension on or off (before loading an image) */
void agc_cpu_set_ext64(agc_cpu_t *cpu, bool on);
/* True if the file starts with the 64K-word extension header */
bool agc_image_is_ext64(const uint8_t *data, size_t size);
void agc_cpu_set_io(agc_cpu_t *cpu, agc_io_read_fn rfn, agc_io_write_fn wfn, void *user);

/* Memory access (12-bit logical address 0000..7777 octal) */
uint16_t agc_mem_read(const agc_cpu_t *cpu, uint16_t addr);
void     agc_mem_write(agc_cpu_t *cpu, uint16_t addr, uint16_t val);

/* Direct fixed bank read/write for loader / disassembler */
uint16_t agc_fixed_get(const agc_cpu_t *cpu, int bank, uint16_t offset);
void     agc_fixed_set(agc_cpu_t *cpu, int bank, uint16_t offset, uint16_t val);

/* Register helpers */
uint16_t agc_get_eb(const agc_cpu_t *cpu);
uint16_t agc_get_fb(const agc_cpu_t *cpu);
uint16_t agc_get_z(const agc_cpu_t *cpu);
uint16_t agc_get_bb(const agc_cpu_t *cpu);
int      agc_get_superbank(const agc_cpu_t *cpu);

/* Interrupts */
void agc_raise_irq(agc_cpu_t *cpu, int irq_id);

/* Execute one instruction (returns MCT consumed, 0 if halted) */
int agc_cpu_step(agc_cpu_t *cpu);

/* Binary image loader (returns number of words loaded, or < 0 on error).
 * An image with the 64K-word header turns ext64 on by itself. */
int agc_load_binary(agc_cpu_t *cpu, const uint8_t *data, size_t size,
                    agc_bin_format_t fmt, uint16_t load_addr);



#endif /* SGNANO_APPS_LIB_CPU_AGC_DEFS_H */

