/*
 * vax_dbg.h - MicroVAX II Real-ROM Verification & Debugging Subsystem
 *
 * Features:
 * - Instruction execution ring-buffer history (64 entries)
 * - Execution breakpoints (up to 8) and physical memory watchpoints (up to 8)
 * - KA630 BDR diagnostic LED transition tracker (F..3 self-test progress)
 * - Selective event logging (EXC, INT, IPR, LED, NXM, TRACE)
 * - KA630 Boot ROM CRC32 & banner validator
 * - MMU virtual-to-physical translation inspector & SCB vector table dumper
 */
#ifndef VAX_DBG_H
#define VAX_DBG_H

#include "vax_defs.h"
#include <stddef.h>

typedef struct vax_cpu vax_cpu_t;

#define VAX_DBG_HIST_SIZE   64
#define VAX_DBG_MAX_BP      8
#define VAX_DBG_MAX_WP      8
#define VAX_DBG_MAX_LEDS    32

/* Logging filter bitmask */
#define VAX_LOG_TRACE  (1u << 0)  /* Every instruction executed */
#define VAX_LOG_EXC    (1u << 1)  /* Faults & traps (ACV, TNV, RESOP, ARITH, CHMx, ...) */
#define VAX_LOG_INT    (1u << 2)  /* Hardware & software interrupts */
#define VAX_LOG_IPR    (1u << 3)  /* MTPR / MFPR accesses */
#define VAX_LOG_LED    (1u << 4)  /* KA630 BDR[3:0] diagnostic LED changes */
#define VAX_LOG_NXM    (1u << 5)  /* Non-existent memory / Machine Check */
#define VAX_LOG_RQ     (1u << 6)  /* Q-bus RQDX3 (MSCP) disk transactions */
#define VAX_LOG_TQ     (1u << 7)  /* Q-bus TK50 (TMSCP) tape transactions */
#define VAX_LOG_DZ     (1u << 8)  /* Q-bus DZQ11 4-line serial events */
#define VAX_LOG_XQ     (1u << 9)  /* Q-bus DEQNA Ethernet transactions */
#define VAX_LOG_ALL    0x3FFu

/* Watchpoint access flags */
#define VAX_WP_READ    (1u << 0)
#define VAX_WP_WRITE   (1u << 1)
#define VAX_WP_RW      (VAX_WP_READ | VAX_WP_WRITE)

typedef struct {
    uint32_t pc;
    uint32_t psl;
    uint32_t sp;
    uint32_t r0;
    uint64_t seq;
    uint8_t  op;
    uint8_t  op2;
} vax_hist_entry_t;

typedef struct {
    bool enabled;
    uint32_t addr;
    uint32_t hits;
} vax_bp_t;

typedef struct {
    bool enabled;
    uint32_t pa;
    uint32_t len;
    uint8_t  mask;     /* VAX_WP_READ / VAX_WP_WRITE */
    uint32_t hits;
} vax_wp_t;

typedef struct {
    uint8_t  led;
    uint32_t pc;
    uint64_t inst;
} vax_led_event_t;

typedef struct vax_dbg {
    /* Fast master enable: true when history, tracing, logging, or bp/wp is active */
    bool active;
    bool history_enabled;

    /* Logging mask and optional trace step countdown */
    uint32_t log_mask;
    uint32_t trace_limit; /* 0 = unlimited while VAX_LOG_TRACE set */

    /* Output callback (routes to hal_puts / printf) */
    void *out_ctx;
    void (*out_fn)(void *ctx, const char *line);

    /* Execution ring buffer */
    vax_hist_entry_t hist[VAX_DBG_HIST_SIZE];
    uint32_t hist_head;
    uint32_t hist_count;

    /* Breakpoints & Watchpoints */
    vax_bp_t bp[VAX_DBG_MAX_BP];
    int bp_count;
    vax_wp_t wp[VAX_DBG_MAX_WP];
    int wp_count;
    bool wp_triggered;
    uint32_t wp_hit_pa;
    uint32_t wp_hit_val;
    bool wp_hit_write;

    /* KA630 BDR LED transition log */
    vax_led_event_t leds[VAX_DBG_MAX_LEDS];
    int led_count;
    uint8_t last_led;
    uint16_t led_seen;         /* Codes logged since the last F: the ROM repeats E/C while sizing memory */

    /* Telemetry counters */
    uint64_t tlb_hits;
    uint64_t tlb_misses;
    uint32_t exc_count;
    uint32_t int_count;
    uint32_t mchk_count;
    uint32_t resop_count;
    uint32_t emul_count;

    /* Back-pointer to CPU (for bus callbacks) */
    vax_cpu_t *cpu;
} vax_dbg_t;

/* Lifecycle */
void vax_dbg_init(vax_dbg_t *dbg, vax_cpu_t *cpu,
                  void (*out_fn)(void *ctx, const char *line), void *out_ctx);
void vax_dbg_reset_stats(vax_dbg_t *dbg);
void vax_dbg_refresh_active(vax_dbg_t *dbg);

/* Breakpoints */
int  vax_dbg_bp_add(vax_dbg_t *dbg, uint32_t addr);
bool vax_dbg_bp_del(vax_dbg_t *dbg, uint32_t addr);
void vax_dbg_bp_clear(vax_dbg_t *dbg);
bool vax_dbg_check_bp(vax_dbg_t *dbg, uint32_t pc);

/* Watchpoints */
int  vax_dbg_wp_add(vax_dbg_t *dbg, uint32_t pa, uint32_t len, uint8_t mask);
bool vax_dbg_wp_del(vax_dbg_t *dbg, int idx);
void vax_dbg_wp_clear(vax_dbg_t *dbg);

/* Internal CPU/Bus Event Hooks */
void vax_dbg_record_step(vax_dbg_t *dbg, uint32_t pc, uint8_t op, uint8_t op2);
void vax_dbg_on_exc(vax_dbg_t *dbg, uint32_t scb_off, uint32_t pc,
                    int pcnt, uint32_t p1, uint32_t p2, bool is_trap);
void vax_dbg_on_int(vax_dbg_t *dbg, uint32_t scb_off, uint8_t ipl, uint32_t pc);
void vax_dbg_on_ipr(vax_dbg_t *dbg, bool is_write, uint32_t reg, uint32_t val, uint32_t pc);
void vax_dbg_on_nxm(vax_dbg_t *dbg, uint32_t pa, bool is_write, uint32_t pc);

/* Diagnostic Inspectors & Formatters */
const char *vax_dbg_scb_name(uint32_t scb_off);
const char *vax_dbg_ipr_name(uint32_t reg);
void vax_dbg_dump_history(vax_dbg_t *dbg, int count);
void vax_dbg_dump_scb(vax_dbg_t *dbg);
void vax_dbg_dump_stats(vax_dbg_t *dbg);
void vax_dbg_inspect_mmu(vax_dbg_t *dbg, bool has_va, uint32_t va);
void vax_dbg_hexdump(vax_dbg_t *dbg, uint32_t addr, uint32_t len, bool use_phys);

/* KA630 Boot ROM Verification Utility */
typedef struct {
    uint32_t size;
    uint32_t crc32;
    bool     valid_size;
    bool     has_ka630_banner;
    char     banner[64];
} vax_rom_info_t;

uint32_t vax_dbg_crc32(const uint8_t *data, size_t len);
bool     vax_dbg_verify_rom(const uint8_t *rom, size_t size, vax_rom_info_t *info);

#endif /* VAX_DBG_H */
