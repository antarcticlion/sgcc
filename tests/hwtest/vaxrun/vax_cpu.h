/*
 * vax_cpu.h - MicroVAX II (DC333 78032 + 78132 FPU) CPU & MMU Core State
 */
#ifndef VAX_CPU_H
#define VAX_CPU_H

#include "vax_defs.h"
#include "vax_bus.h"
#include "vax_dbg.h"

/* Direct-mapped Software Translation Buffer (TLB)
 * 512 entries * 16 bytes = 8 KB (fits cleanly in PSRAM or SRAM) */
#define VAX_TLB_BITS   9
#define VAX_TLB_SIZE   (1u << VAX_TLB_BITS)
#define VAX_TLB_MASK   (VAX_TLB_SIZE - 1u)

typedef struct {
    uint32_t tag;      /* VPN (va >> 9) | valid bit (1u << 31) */
    uint32_t pte;      /* Cached PTE */
    uint32_t pa_base;  /* Physical page base (PFN << 9) */
    uint8_t *host_ptr; /* Direct pointer into bus->ram page, or NULL for I/O */
} vax_tlb_entry_t;

/* Fault information latched when a memory/operand/instruction fault occurs */
typedef struct {
    bool active;
    uint32_t vector;   /* SCB vector (e.g., SCB_ACV, SCB_TNV, SCB_RESOP...) */
    uint32_t param1;   /* Fault param (MMU flags or arithmetic code) */
    uint32_t param2;   /* Faulting VA (for ACV/TNV) */
    int param_count;   /* Number of extra longwords pushed before PC/PSL (0..2) */
    bool is_trap;      /* true = trap (push post-inst PC), false = fault (rollback PC/regs) */
} vax_fault_t;

/* Register rollback log for VAX demand-paging instruction restart */
#define VAX_MAX_ROLLBACK 8
typedef struct {
    uint8_t reg;
    uint32_t old_val;
} vax_rollback_entry_t;

/* Console I/O callbacks */
typedef struct {
    void *ctx;
    void (*tx_char)(void *ctx, uint8_t ch);
    int  (*rx_poll)(void *ctx); /* returns 0..255 if char available, -1 if none */
} vax_console_ops_t;

typedef struct vax_cpu {
    /* Architectural Registers */
    uint32_t r[16];      /* R0..R11, AP(12), FP(13), SP(14), PC(15) */
    uint32_t psl;        /* Processor Status Longword */
    uint32_t stk[5];     /* KSP, ESP, SSP, USP, ISP */

    /* MMU IPRs */
    uint32_t p0br;
    uint32_t p0lr;
    uint32_t p1br;
    uint32_t p1lr;
    uint32_t sbr;
    uint32_t slr;
    uint32_t mapen;

    /* System / Context / Interrupt IPRs */
    uint32_t pcbb;
    uint32_t scbb;
    uint32_t astlvl;
    uint32_t sisr;
    uint32_t iccs;
    uint32_t pme;
    uint32_t savisp;
    uint32_t savpc;
    uint32_t savpsl;

    /* Console UART IPRs (RXCS/RXDB/TXCS/TXDB) */
    uint32_t rxcs;
    uint32_t rxdb;
    uint32_t txcs;
    uint32_t txdb;
    uint32_t tx_delay;   /* Small pacing counter so OS sees realistic TX ready */
    bool     tx_int_pending; /* Edge-triggered console TX interrupt latch */

    /* Interval clock (100 Hz on MicroVAX II) */
    bool clock_pending;
    uint32_t clock_div;        /* Instruction counter for 100 Hz tick */
    uint32_t clock_period;     /* Instructions per 10ms tick (default 10000) */
    uint32_t rtc_sub_ticks;    /* Counts 100 Hz ticks -> 1 Hz MC146818 RTC tick */

    /* Pending highest interrupt cache */
    uint8_t pending_ipl;
    uint32_t pending_vec;
    int pending_src;           /* 0=none, 1=sw, 2=clock, 3=rx, 4=tx, 5=qbus */
    int pending_qdev;          /* Q-bus device index when pending_src == 5 */

    /* Software Translation Buffer (split process / system for fast LDPCTX) */
    vax_tlb_entry_t tlb_proc[VAX_TLB_SIZE];
    vax_tlb_entry_t tlb_sys[VAX_TLB_SIZE];

    /* Instruction execution / rollback state */
    uint32_t inst_pc;          /* PC at start of current instruction */
    vax_rollback_entry_t rb[VAX_MAX_ROLLBACK];
    int rb_count;
    vax_fault_t fault;
    bool prefetched;           /* Next instruction was fetched before MAPEN changed */
    bool mapen_next;           /* MAPEN after that instruction */

    /* Stop / diagnostics */
    vax_stop_reason_t stop_reason;
    uint32_t halt_pc;
    uint64_t inst_count;
    bool rom_console;          /* Halt conditions restart the boot ROM, as on the real machine,
                                * instead of stopping the simulator (see vax_cpu_boot_rom) */
    bool trap_unimpl_to_scb;   /* true: emulate/resop via SCB (BSD mode), false: stop */

    /* Physical bus, console callbacks, and optional debugger */
    vax_bus_t *bus;
    vax_console_ops_t con;
    vax_dbg_t *dbg;
} vax_cpu_t;

/* =========================================================================
 * CPU Lifecycle & Execution API
 * ========================================================================= */
void vax_cpu_init(vax_cpu_t *cpu, vax_bus_t *bus);
void vax_cpu_reset(vax_cpu_t *cpu);
void vax_cpu_boot_rom(vax_cpu_t *cpu); /* Reset + power-up entry into the KA630 ROM */
void vax_cpu_set_console(vax_cpu_t *cpu, const vax_console_ops_t *con);
void vax_cpu_set_debugger(vax_cpu_t *cpu, vax_dbg_t *dbg);

/* Execute 1 instruction (returns VAX_STOP_NONE if normal, else stop reason) */
vax_stop_reason_t vax_cpu_step(vax_cpu_t *cpu);

/* Execute up to max_steps instructions (0 = run until halt/break) */
vax_stop_reason_t vax_cpu_run(vax_cpu_t *cpu, uint32_t max_steps,
                              bool (*poll_break)(void *ctx), void *poll_ctx);

/* Console input injection (e.g., from HAL keyboard poll) */
void vax_cpu_console_rx(vax_cpu_t *cpu, uint8_t ch);

/* Timer tick trigger (can also be driven automatically via clock_div) */
void vax_cpu_clock_tick(vax_cpu_t *cpu);

/* Interrupt evaluation */
void vax_eval_int(vax_cpu_t *cpu);

/* =========================================================================
 * MMU & Virtual Memory API (implemented in vax_mmu.c)
 * ========================================================================= */
void vax_tlb_invalidate_all(vax_cpu_t *cpu);
void vax_tlb_map_prefetched(vax_cpu_t *cpu);
void vax_tlb_invalidate_proc(vax_cpu_t *cpu);
void vax_tlb_invalidate_single(vax_cpu_t *cpu, uint32_t va);
bool vax_tlb_check(vax_cpu_t *cpu, uint32_t va);

/* Translate VA -> PA for given mode & write intent. Sets cpu->fault on error. */
bool vax_mmu_translate(vax_cpu_t *cpu, uint32_t va, int mode, int acc,
                       uint32_t *out_pa, uint8_t **out_host_ptr);

/* PROBER / PROBEW check (does not trigger fault, returns true if accessible) */
bool vax_mmu_probe(vax_cpu_t *cpu, uint32_t va, int mode, int acc);

/* Virtual memory reads/writes (current access mode, handles page crossings) */
uint8_t  vax_read8(vax_cpu_t *cpu, uint32_t va);
uint16_t vax_read16(vax_cpu_t *cpu, uint32_t va);
uint32_t vax_read32(vax_cpu_t *cpu, uint32_t va);
uint64_t vax_read64(vax_cpu_t *cpu, uint32_t va);
void     vax_write8(vax_cpu_t *cpu, uint32_t va, uint8_t val);
void     vax_write16(vax_cpu_t *cpu, uint32_t va, uint16_t val);
void     vax_write32(vax_cpu_t *cpu, uint32_t va, uint32_t val);
void     vax_write64(vax_cpu_t *cpu, uint32_t va, uint64_t val);

/* Mode-explicit virtual memory access (for CHMx, exception stack, etc.) */
uint32_t vax_read32_mode(vax_cpu_t *cpu, uint32_t va, int mode);
void     vax_write32_mode(vax_cpu_t *cpu, uint32_t va, uint32_t val, int mode);

/* Fault helper */
void vax_raise_fault(vax_cpu_t *cpu, uint32_t vec, int pcnt,
                     uint32_t p1, uint32_t p2, bool is_trap);

/* =========================================================================
 * 78132 FPU Helpers (implemented in vax_fpu.c)
 * ========================================================================= */
/* Convert VAX F/D/G float to/from IEEE double (uses RP2350 DCP on sgnano) */
bool vax_f_is_resop(uint32_t f);
bool vax_d_is_resop(uint64_t d);
bool vax_g_is_resop(uint64_t g);
double   vax_f_to_double(uint32_t f);
uint32_t vax_double_to_f(double v, uint32_t *flags_out, bool *ovf, bool *und);
double   vax_d_to_double(uint64_t d);
uint64_t vax_double_to_d(double v, uint32_t *flags_out, bool *ovf, bool *und);
double   vax_g_to_double(uint64_t g);
uint64_t vax_double_to_g(double v, uint32_t *flags_out, bool *ovf, bool *und);

/* Short literal conversion for F/D/G float */
uint32_t vax_lit_to_f(uint8_t lit);
uint64_t vax_lit_to_d(uint8_t lit);
uint64_t vax_lit_to_g(uint8_t lit);

/* VAX Floating Compare / Test helpers */

/* Exact (integer) arithmetic used by the instructions. Results are truncated to 64 bits, which
 * leaves the half-up rounding done by vax_fp_pack() correct for all three formats. */
typedef enum { VAX_FP_F, VAX_FP_D, VAX_FP_G } vax_fp_fmt_t;
typedef struct {
    uint64_t m;    /* Fraction with the binary point on the left: bit 63 set, or 0 for zero */
    int32_t  e;    /* value = m / 2^64 * 2^e */
    bool     neg;
} vax_ufp_t;
vax_ufp_t vax_fp_unpack(vax_fp_fmt_t fmt, uint64_t raw);
uint64_t  vax_fp_pack(vax_fp_fmt_t fmt, vax_ufp_t v, uint32_t *cc, bool *ovf, bool *und);
vax_ufp_t vax_fp_from_int(int32_t v);
int32_t   vax_fp_to_int(vax_ufp_t v, int bits, bool rounded, bool *ovf);
int       vax_fp_cmp(vax_ufp_t a, vax_ufp_t b);
vax_ufp_t vax_fp_add(vax_ufp_t a, vax_ufp_t b);
vax_ufp_t vax_fp_mul(vax_ufp_t a, vax_ufp_t b, uint64_t mask);
vax_ufp_t vax_fp_div(vax_ufp_t a, vax_ufp_t b); /* a / b, b != 0 */
vax_ufp_t vax_fp_fraction(vax_ufp_t v);

#endif /* VAX_CPU_H */
