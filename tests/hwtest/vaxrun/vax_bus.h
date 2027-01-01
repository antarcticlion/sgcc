/*
 * vax_bus.h - MicroVAX II (KA630) Physical Bus & Peripheral Interface
 *
 * Provides RAM, KA630 Boot ROM, KA630 CPU/System Registers (BDR/MSER/CEAR/DEAR),
 * MC146818 NVRAM/RTC (with 1 Hz tick), Q-bus Map registers, debug hooks, and an
 * extensible Q-bus I/O handler table for Phase 2b peripherals (RQDX3/MSCP, etc.).
 */
#ifndef VAX_BUS_H
#define VAX_BUS_H

#include "vax_defs.h"

#define VAX_QBUS_MAX_DEVS 8

typedef struct vax_bus vax_bus_t;

/* Q-bus I/O device callback (for Phase 2b peripherals: RQDX3, DZQ11, DEQNA) */
typedef struct {
    const char *name;
    uint32_t base_addr;   /* Physical address in 0x20000000..0x20001FFF */
    uint32_t size;        /* Size in bytes */
    void *ctx;
    uint32_t (*read)(void *ctx, uint32_t offset, int size);
    void (*write)(void *ctx, uint32_t offset, uint32_t val, int size);
    void (*reset)(void *ctx);
    uint8_t (*poll_irq)(void *ctx, uint32_t *out_vector); /* non-destructive peek: IPL 20..23 or 0 */
    void (*ack_irq)(void *ctx); /* called when CPU delivers the IRQ */
    bool (*tick)(void *ctx);    /* optional per-instruction tick; returns true while still active */
} vax_qbus_dev_t;

struct vax_bus {
    uint8_t *ram;
    uint32_t ram_size;

    uint8_t *rom;         /* 64 KB KA630 ROM */
    uint32_t rom_size;
    bool rom_loaded;

    /* KA630 system registers */
    uint32_t bdr;         /* 0x20080000 Boot & Diagnostic Register */
    uint32_t mser;        /* 0x20080004 Memory System Error Register */
    uint32_t cear;        /* 0x20080008 CPU Error Address Register */
    uint32_t dear;        /* 0x2008000C DMA Error Address Register */
    uint16_t ipcr;        /* 0x20001F40 Interprocessor Communication Register */

    /* Q-bus Map Registers (8192 entries, optional lazy allocation = 32 KB) */
    uint32_t *qmap;

    /* MC146818 TOY Clock / 64-byte NVRAM (KA630 0x200B8000..0x200B807F) */
    uint8_t nvram[64];

    /* Registered Q-bus I/O devices */
    vax_qbus_dev_t qdevs[VAX_QBUS_MAX_DEVS];
    int qdev_count;
    bool qdev_tick_active;

    /* Built-in VMB driver page (vax_boot.c): code + registers outside the real KA630 map.
     * Present only after a built-in disk boot; vax_bus_reset removes it. */
    vax_qbus_dev_t vmb_dev;

    /* Bus fault status (set on NXM - Non-Existent Memory) */
    bool nxm_fault;
    bool nxm_is_write;
    uint32_t nxm_addr;

    /* Optional Debug / ROM Verification Hooks (NULL when unused) */
    void *dbg_ctx;
    void (*on_bdr_led)(void *ctx, uint8_t old_led, uint8_t new_led);
    void (*on_mem_access)(void *ctx, uint32_t pa, int size, bool is_write, uint32_t val);
    bool watch_active;    /* Fast-path guard so normal RAM access stays branch-predicted */
};

/* Lifecycle */
bool vax_bus_init(vax_bus_t *bus, uint8_t *ram_buf, uint32_t ram_size);
void vax_bus_reset(vax_bus_t *bus);   /* Power-up */
void vax_bus_ioreset(vax_bus_t *bus); /* MTPR IORESET: keeps the battery-backed clock/NVRAM */
void vax_bus_free(vax_bus_t *bus);

/* ROM attachment */
bool vax_bus_attach_rom(vax_bus_t *bus, uint8_t *rom_buf, uint32_t rom_size);

/* Q-bus device registration */
bool vax_bus_register_qdev(vax_bus_t *bus, const vax_qbus_dev_t *dev);

/* Advance MC146818 TOY clock by 1 second (called at 1 Hz from CPU clock divider) */
void vax_bus_rtc_tick(vax_bus_t *bus);
void vax_bus_rtc_set_utc(vax_bus_t *bus, uint64_t unix_sec);
void vax_bus_nvram_load(vax_bus_t *bus, const uint8_t *buf64);
void vax_bus_nvram_save(const vax_bus_t *bus, uint8_t *buf64);

/* Physical memory access (1, 2, or 4 bytes, little-endian) */
uint8_t  vax_phys_read8(vax_bus_t *bus, uint32_t pa);
uint16_t vax_phys_read16(vax_bus_t *bus, uint32_t pa);
uint32_t vax_phys_read32(vax_bus_t *bus, uint32_t pa);
void     vax_phys_write8(vax_bus_t *bus, uint32_t pa, uint8_t val);
void     vax_phys_write16(vax_bus_t *bus, uint32_t pa, uint16_t val);
void     vax_phys_write32(vax_bus_t *bus, uint32_t pa, uint32_t val);

bool vax_bus_qbus_dma_read(vax_bus_t *bus, uint32_t qaddr, uint8_t *dst, uint32_t len);
bool vax_bus_qbus_dma_write(vax_bus_t *bus, uint32_t qaddr, const uint8_t *src, uint32_t len);
void vax_bus_qbus_map_identity(vax_bus_t *bus, uint32_t max_bytes);

/* Fast RAM pointer lookup for TLB direct-hit path (returns NULL if not RAM or watch active) */
static inline uint8_t *vax_bus_ram_ptr(vax_bus_t *bus, uint32_t pa) {
    if (!bus->watch_active && pa < bus->ram_size) {
        return bus->ram + pa;
    }
    return NULL;
}

#endif /* VAX_BUS_H */
