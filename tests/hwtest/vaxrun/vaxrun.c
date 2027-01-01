/*
 * vaxrun.c - Runs one VAX user program on the host, without an operating system
 *
 *   vaxrun [options] image [args...]
 *
 * Images: 4.3BSD a.out (0407, 0410, 0413) and "SGVAX" flat images (see load_sgvax).
 * The CPU is vax_cpu.c / vax_fpu.c, unchanged. This file takes the place of vax_mmu.c, vax_bus.c
 * and vax_dbg.c: the program runs in user mode in a flat memory, its exceptions go through the
 * normal SCB path to addresses in a small "kernel" page, and the host does the kernel's work there.
 * CHMK is served with the 4.3BSD numbers and conventions.
 *
 * Exit status: that of the program; 128 + n if it sends itself signal n; 125 if it fails
 * (exception, unsupported instruction or system call); 124 at the instruction limit; 126 if the
 * image cannot be loaded. The last three also print a line that begins "vaxrun:" on stderr.
 *
 * Needs only C11. SPDX-License-Identifier: MIT
 */
#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_NONSTDC_NO_WARNINGS
#define _CRT_DECLARE_NONSTDC_NAMES 1 /* O_RDONLY etc., also with /std:c11 */
#elif !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#include "vax_cpu.h"
#include "vax_disasm.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <io.h>
#define HOST(f) _##f
typedef struct _stat64 host_stat_t;
#define host_stat(p, s) _stat64(p, s)
#define host_fstat(f, s) _fstat64(f, s)
#define host_lseek(f, o, w) _lseeki64(f, o, w)
#else
#include <unistd.h>
#define HOST(f) f
#define O_BINARY 0
typedef struct stat host_stat_t;
#define host_stat(p, s) stat(p, s)
#define host_fstat(f, s) fstat(f, s)
#define host_lseek(f, o, w) lseek(f, o, w)
#endif

#define EXIT_LIMIT 124
#define EXIT_FAULT 125
#define EXIT_LOAD  126

#define BSD_STACK_TOP 0x7FFFEC00u /* USRSTACK of 4.3BSD */
#define BSD_PAGE      1024u       /* CLBYTES */
#define KERN_BASE     0x80000000u /* Kernel stack page, then one 4-byte entry per SCB vector */
#define KERN_VEC      (KERN_BASE + 0x1000u)
#define KERN_SP       (KERN_BASE + 0x1000u)
#define MAX_FD        64

typedef struct {
    uint32_t base, size;   /* Mapped addresses: base .. base + size - 1 */
    uint32_t ro_end;       /* Addresses below this are read-only */
    uint8_t *mem;
    uint32_t cap;          /* Bytes allocated */
} region_t;

static region_t g_low, g_stack;    /* g_stack is unused (size 0) when the stack is in g_low */
static uint8_t g_kern[0x1000];
static vax_cpu_t g_cpu;
static vax_bus_t g_bus;
static uint32_t g_brk_min, g_brk_max;
static uint64_t g_insns, g_limit;
static bool g_trace, g_count, g_emulated_ok;
static int g_fd[MAX_FD];

/* ------------------------------------------------------------------------- memory */

static uint8_t *map(uint32_t va, uint32_t len, int mode, int acc) {
    if (va - g_low.base < g_low.size && len <= g_low.size - (va - g_low.base)) {
        if (acc == VAX_ACC_WRITE && va < g_low.ro_end && mode != VAX_MODE_K) return NULL;
        return g_low.mem + (va - g_low.base);
    }
    if (va - g_stack.base < g_stack.size && len <= g_stack.size - (va - g_stack.base))
        return g_stack.mem + (va - g_stack.base);
    if (mode == VAX_MODE_K && va - KERN_BASE < sizeof(g_kern) && len <= sizeof(g_kern) - (va - KERN_BASE))
        return g_kern + (va - KERN_BASE);
    return NULL;
}

static uint64_t get(vax_cpu_t *cpu, uint32_t va, uint32_t len, int mode) {
    const uint8_t *p = map(va, len, mode, VAX_ACC_READ);
    uint64_t v = 0;
    if (!p) {
        while (len > 1u && map(va, 1, mode, VAX_ACC_READ)) { va++; len--; } /* First bad address */
        vax_raise_fault(cpu, SCB_ACV, 2, 0, va, false);
        return 0;
    }
    for (uint32_t i = len; i-- > 0u;) v = (v << 8) | p[i];
    return v;
}

static void put(vax_cpu_t *cpu, uint32_t va, uint32_t len, uint64_t v, int mode) {
    uint8_t *p = map(va, len, mode, VAX_ACC_WRITE);
    if (!p) {
        while (len > 1u && map(va, 1, mode, VAX_ACC_WRITE)) { va++; len--; }
        vax_raise_fault(cpu, SCB_ACV, 2, 4, va, false);
        return;
    }
    for (uint32_t i = 0; i < len; i++) p[i] = (uint8_t)(v >> (8u * i));
}

static int cur(const vax_cpu_t *cpu) { return (int)PSL_GET_CUR(cpu->psl); }

/* The interface of vax_mmu.c */
uint8_t  vax_read8(vax_cpu_t *c, uint32_t va)  { return (uint8_t)get(c, va, 1, cur(c)); }
uint16_t vax_read16(vax_cpu_t *c, uint32_t va) { return (uint16_t)get(c, va, 2, cur(c)); }
uint32_t vax_read32(vax_cpu_t *c, uint32_t va) { return (uint32_t)get(c, va, 4, cur(c)); }
uint64_t vax_read64(vax_cpu_t *c, uint32_t va) { return get(c, va, 8, cur(c)); }
void vax_write8(vax_cpu_t *c, uint32_t va, uint8_t v)   { put(c, va, 1, v, cur(c)); }
void vax_write16(vax_cpu_t *c, uint32_t va, uint16_t v) { put(c, va, 2, v, cur(c)); }
void vax_write32(vax_cpu_t *c, uint32_t va, uint32_t v) { put(c, va, 4, v, cur(c)); }
void vax_write64(vax_cpu_t *c, uint32_t va, uint64_t v) { put(c, va, 8, v, cur(c)); }
uint32_t vax_read32_mode(vax_cpu_t *c, uint32_t va, int mode) { return (uint32_t)get(c, va, 4, mode); }
void vax_write32_mode(vax_cpu_t *c, uint32_t va, uint32_t v, int mode) { put(c, va, 4, v, mode); }
bool vax_mmu_probe(vax_cpu_t *c, uint32_t va, int mode, int acc) {
    (void)c;
    return map(va, 1, mode, acc) != NULL;
}
bool vax_mmu_translate(vax_cpu_t *c, uint32_t va, int mode, int acc, uint32_t *pa, uint8_t **hp) {
    uint8_t *p = map(va, 1, mode, acc);
    if (pa) *pa = va;
    if (hp) *hp = p;
    if (!p) vax_raise_fault(c, SCB_ACV, 2, acc == VAX_ACC_WRITE ? 4u : 0u, va, false);
    return p != NULL;
}
void vax_tlb_invalidate_all(vax_cpu_t *c) { (void)c; }
void vax_tlb_invalidate_proc(vax_cpu_t *c) { (void)c; }
void vax_tlb_map_prefetched(vax_cpu_t *c) { (void)c; }
void vax_tlb_invalidate_single(vax_cpu_t *c, uint32_t va) { (void)c; (void)va; }
bool vax_tlb_check(vax_cpu_t *c, uint32_t va) { (void)c; (void)va; return true; }

/* The interface of vax_bus.c. Physical memory is used for the SCB and by the disassembler only. */
uint32_t vax_phys_read32(vax_bus_t *b, uint32_t pa) { (void)b; return pa < 0x200u ? KERN_VEC + pa : 0; }
uint8_t vax_phys_read8(vax_bus_t *b, uint32_t pa) {
    const uint8_t *p = map(pa, 1, VAX_MODE_U, VAX_ACC_READ);
    (void)b;
    return p ? *p : 0;
}
void vax_phys_write32(vax_bus_t *b, uint32_t pa, uint32_t v) { (void)b; (void)pa; (void)v; }
void vax_bus_ioreset(vax_bus_t *b) { (void)b; }
void vax_bus_rtc_tick(vax_bus_t *b) { (void)b; }

/* The interface of vax_dbg.c: never called, because cpu->dbg is NULL */
bool vax_dbg_check_bp(vax_dbg_t *d, uint32_t pc) { (void)d; (void)pc; return false; }
void vax_dbg_record_step(vax_dbg_t *d, uint32_t pc, uint8_t op, uint8_t op2) { (void)d; (void)pc; (void)op; (void)op2; }
void vax_dbg_on_exc(vax_dbg_t *d, uint32_t off, uint32_t pc, int n, uint32_t p1, uint32_t p2, bool trap) {
    (void)d; (void)off; (void)pc; (void)n; (void)p1; (void)p2; (void)trap;
}
void vax_dbg_on_int(vax_dbg_t *d, uint32_t off, uint8_t ipl, uint32_t pc) { (void)d; (void)off; (void)ipl; (void)pc; }
void vax_dbg_on_ipr(vax_dbg_t *d, bool wr, uint32_t r, uint32_t v, uint32_t pc) { (void)d; (void)wr; (void)r; (void)v; (void)pc; }
void vax_dbg_on_nxm(vax_dbg_t *d, uint32_t pa, bool wr, uint32_t pc) { (void)d; (void)pa; (void)wr; (void)pc; }

/* ------------------------------------------------------------------------- reports */

static void finish(int status) {
    fflush(stdout);
    if (g_count) fprintf(stderr, "vaxrun: %llu instructions\n", (unsigned long long)g_insns);
    exit(status);
}

static uint32_t show_insn(uint32_t pc) {
    char text[160];
    uint32_t n = 1;
    if (!map(pc, 1, VAX_MODE_U, VAX_ACC_READ)) {
        fprintf(stderr, "  %08X: (no memory)\n", (unsigned)pc);
        return n;
    }
    n = vax_disasm_one(&g_cpu, pc, true, text, sizeof(text));
    fprintf(stderr, "  %08X: %s\n", (unsigned)pc, text);
    return n ? n : 1u;
}

/* State of the user program at the failing instruction */
static void fail(uint32_t pc, uint32_t sp, const char *what) {
    fflush(stdout);
    fprintf(stderr, "vaxrun: %s at PC %08X\n", what, (unsigned)pc);
    show_insn(pc);
    for (int i = 0; i < 14; i++)
        fprintf(stderr, "  %s%d=%08X%s", i < 10 ? " R" : "R", i, (unsigned)g_cpu.r[i], i % 4 == 3 ? "\n" : "");
    fprintf(stderr, "   SP=%08X\n", (unsigned)sp);
    uint32_t fp = g_cpu.r[VAX_FP]; /* CALLS frames: saved FP at 12(FP), return address at 16(FP) */
    for (int i = 0; i < 16; i++) {
        const uint8_t *f = map(fp, 20, VAX_MODE_U, VAX_ACC_READ);
        if (!f) break;
        uint32_t next = f[12] | (uint32_t)f[13] << 8 | (uint32_t)f[14] << 16 | (uint32_t)f[15] << 24;
        uint32_t ret  = f[16] | (uint32_t)f[17] << 8 | (uint32_t)f[18] << 16 | (uint32_t)f[19] << 24;
        fprintf(stderr, "  called from %08X\n", (unsigned)ret);
        if (next <= fp) break;
        fp = next;
    }
    finish(EXIT_FAULT);
}

static void load_error(const char *path, const char *what) {
    fprintf(stderr, "vaxrun: %s: %s\n", path, what);
    exit(EXIT_LOAD);
}

/* ------------------------------------------------------------------------- system calls */

/* errno values 1..34 are the same in 4.3BSD and on the hosts; the rest become EIO */
static int bsd_errno(void) { return errno >= 1 && errno <= 34 ? errno : 5; }

static void *host_buf(uint32_t va, uint32_t len, int acc) {
    static uint8_t none;
    if (len == 0u) return &none;
    return map(va, len, VAX_MODE_U, acc);
}

static const char *host_path(uint32_t va) {
    for (uint32_t n = 0; n < 1024u; n++) {
        const uint8_t *p = map(va + n, 1, VAX_MODE_U, VAX_ACC_READ);
        if (!p) return NULL;
        if (!*p) return (const char *)map(va, n + 1u, VAX_MODE_U, VAX_ACC_READ);
    }
    return NULL;
}

static int new_fd(int host) {
    if (host < 0) return -bsd_errno();
    for (int i = 0; i < MAX_FD; i++) {
        if (g_fd[i] < 0) { g_fd[i] = host; return i; }
    }
    HOST(close)(host);
    return -24; /* EMFILE */
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

static int put_stat(uint32_t va, const host_stat_t *st) {
    uint8_t *p = map(va, 64, VAX_MODE_U, VAX_ACC_WRITE);
    if (!p) return -14;
    memset(p, 0, 64);
    put32(p + 4, (uint32_t)st->st_ino);
    put16(p + 8, (uint32_t)st->st_mode);   /* The file type bits are the same */
    put16(p + 10, (uint32_t)st->st_nlink);
    put32(p + 20, (uint32_t)st->st_size);
    put32(p + 24, (uint32_t)st->st_atime);
    put32(p + 32, (uint32_t)st->st_mtime);
    put32(p + 40, (uint32_t)st->st_ctime);
    put32(p + 48, BSD_PAGE);               /* st_blksize */
    put32(p + 52, ((uint32_t)st->st_size + 511u) / 512u);
    return 0;
}

/* Returns the result, or -errno. a[] are the arguments at 4(AP). */
static int64_t syscall_bsd(uint32_t num, const uint32_t *a, uint32_t pc, uint32_t sp) {
    const char *path;
    void *buf;
    host_stat_t st;
    int fd = a[0] < MAX_FD ? g_fd[a[0]] : -1;
    char msg[64];

    switch (num) {
        case 1: /* exit */
            finish((int)(a[0] & 0xFFu));
            return 0;
        case 3: case 4: { /* read, write */
            if (fd < 0) return -9;
            if (a[2] > (uint32_t)INT_MAX) return -22;
            buf = host_buf(a[1], a[2], num == 3u ? VAX_ACC_WRITE : VAX_ACC_READ);
            if (!buf) return -14;
            long n = num == 3u ? (long)HOST(read)(fd, buf, a[2]) : (long)HOST(write)(fd, buf, a[2]);
            return n < 0 ? -bsd_errno() : n;
        }
        case 5: case 8: { /* open, creat */
            uint32_t f = num == 8u ? 0x601u : a[1];
            uint32_t mode = num == 8u ? a[1] : a[2];
            if (!(path = host_path(a[0]))) return -14;
            int h = (f & 3u) == 0u ? O_RDONLY : (f & 3u) == 1u ? O_WRONLY : O_RDWR;
            if (f & 0x008u) h |= O_APPEND;
            if (f & 0x200u) h |= O_CREAT;
            if (f & 0x400u) h |= O_TRUNC;
            if (f & 0x800u) h |= O_EXCL;
#ifdef _WIN32
            mode = (mode & 0200u) ? (_S_IREAD | _S_IWRITE) : _S_IREAD;
#endif
            return new_fd(HOST(open)(path, h | O_BINARY, (int)(mode & 0777u)));
        }
        case 6: /* close */
            if (fd < 0) return -9;
            g_fd[a[0]] = -1;
            return fd > 2 && HOST(close)(fd) < 0 ? -bsd_errno() : 0;
        case 10: /* unlink */
            if (!(path = host_path(a[0]))) return -14;
            return HOST(unlink)(path) < 0 ? -bsd_errno() : 0;
        case 15: /* chmod */
#ifdef _WIN32
            return 0;
#else
            if (!(path = host_path(a[0]))) return -14;
            return chmod(path, (mode_t)(a[1] & 0777u)) < 0 ? -bsd_errno() : 0;
#endif
        case 17: /* brk */
            if (a[0] < g_brk_min || a[0] > g_brk_max) return -12;
            if (g_stack.size) { /* Released memory reads as zero when it is taken again */
                uint32_t size = ((a[0] + BSD_PAGE - 1u) & ~(BSD_PAGE - 1u)) - g_low.base;
                if (size < g_low.size) memset(g_low.mem + size, 0, g_low.size - size);
                g_low.size = size;
            }
            return 0;
        case 19: { /* lseek */
            if (fd < 0) return -9;
            if (a[2] > 2u) return -22;
            long long n = (long long)host_lseek(fd, (int32_t)a[1], a[2] == 0u ? SEEK_SET : a[2] == 1u ? SEEK_CUR : SEEK_END);
            return n < 0 ? -bsd_errno() : (int64_t)(uint32_t)n;
        }
        case 20: return 2;                                    /* getpid */
        case 24: case 25: case 43: case 47: return 0;         /* getuid, geteuid, getegid, getgid */
        case 33: /* access */
            if (!(path = host_path(a[0]))) return -14;
            return HOST(access)(path, (int)(a[1] & 6u)) < 0 ? -bsd_errno() : 0;
        case 37: /* kill: itself only */
            if (a[0] != 2u && a[0] != 0u) return -3;
            if (a[1] == 0u) return 0;
            snprintf(msg, sizeof(msg), "program sent itself signal %u", (unsigned)(a[1] & 31u));
            fprintf(stderr, "vaxrun: %s at PC %08X\n", msg, (unsigned)pc);
            finish(128 + (int)(a[1] & 31u));
            return 0;
        case 38: case 40: /* stat, lstat */
            if (!(path = host_path(a[0]))) return -14;
            return host_stat(path, &st) < 0 ? -bsd_errno() : put_stat(a[1], &st);
        case 54: return fd < 0 ? -9 : -25;                    /* ioctl: nothing is a terminal */
        case 60: return 022;                                  /* umask */
        case 62: /* fstat */
            if (fd < 0) return -9;
            return host_fstat(fd, &st) < 0 ? -bsd_errno() : put_stat(a[1], &st);
        case 64: return BSD_PAGE;                             /* getpagesize */
        case 89: return MAX_FD;                               /* getdtablesize */
        case 108: case 109: case 110: case 112: return 0;     /* sigvec, sigblock, sigsetmask, sigstack: no signals */
        case 116: { /* gettimeofday */
            uint8_t *p = a[0] ? map(a[0], 8, VAX_MODE_U, VAX_ACC_WRITE) : NULL;
            uint8_t *z = a[1] ? map(a[1], 8, VAX_MODE_U, VAX_ACC_WRITE) : NULL;
            if ((a[0] && !p) || (a[1] && !z)) return -14;
            if (p) { put32(p, (uint32_t)time(NULL)); put32(p + 4, 0); }
            if (z) memset(z, 0, 8);
            return 0;
        }
        case 128: { /* rename */
            const char *to = host_path(a[1]);
            if (!(path = host_path(a[0])) || !to) return -14;
#ifdef _WIN32
            if (HOST(access)(path, 0) == 0) HOST(unlink)(to); /* rename() does not replace there */
#endif
            return rename(path, to) < 0 ? -bsd_errno() : 0;
        }
        default:
            snprintf(msg, sizeof(msg), "unsupported system call %u", (unsigned)num);
            fail(pc, sp, msg);
            return 0;
    }
}

/* ------------------------------------------------------------------------- exceptions */

static uint32_t kpop(void) {
    uint32_t v = (uint32_t)get(&g_cpu, g_cpu.r[VAX_SP], 4, VAX_MODE_K);
    g_cpu.r[VAX_SP] += 4u;
    return v;
}

/* The CPU has entered kernel mode: do what the kernel would do there, and return */
static void kernel(uint32_t at) {
    static const char *const arith[11] = {
        "arithmetic exception", "integer overflow", "integer division by zero", "floating overflow",
        "floating division by zero", "floating underflow", "decimal overflow", "subscript out of range",
        "floating overflow", "floating division by zero", "floating underflow"
    };
    uint32_t vec = g_cpu.r[VAX_PC] - KERN_VEC;
    uint32_t p1 = 0, p2 = 0, pc, psl, usp = g_cpu.stk[VAX_MODE_U];
    char msg[96];

    if (vec == SCB_ACV || vec == SCB_TNV) { p1 = kpop(); p2 = kpop(); }
    else if (vec == SCB_ARITH || (vec >= SCB_CHMK && vec <= SCB_CHMU)) p1 = kpop();
    pc = kpop();
    psl = kpop();

    if (vec == SCB_CHMK) {
        uint32_t a[6], ap = g_cpu.r[VAX_AP] + 4u;
        uint32_t num = p1;
        for (int i = 0; i < 6; i++) {
            const uint8_t *p = map(ap + 4u * (uint32_t)i, 4, VAX_MODE_U, VAX_ACC_READ);
            a[i] = p ? p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24 : 0u;
        }
        int64_t r = syscall_bsd(num, a, at, usp);
        if (r < 0) {
            g_cpu.r[0] = (uint32_t)-r;
            psl |= PSL_C;
        } else {
            g_cpu.r[0] = (uint32_t)r; /* R1 stays: none of these calls has a second result */
            psl &= ~PSL_C;
        }
        g_cpu.psl = psl;
        g_cpu.r[VAX_PC] = pc;
        g_cpu.stk[VAX_MODE_K] = KERN_SP;
        g_cpu.r[VAX_SP] = usp;
        return;
    }
    switch (vec) {
        case SCB_ACV: case SCB_TNV:
            snprintf(msg, sizeof(msg), "bad %s of address %08X", (p1 & 4u) ? "write" : "read", (unsigned)p2);
            break;
        case SCB_ARITH:   snprintf(msg, sizeof(msg), "%s", arith[p1 <= 10u ? p1 : 0u]); break;
        case SCB_RESOP:   snprintf(msg, sizeof(msg), "reserved or privileged instruction"); break;
        case SCB_RESOPND: snprintf(msg, sizeof(msg), "reserved operand"); break;
        case SCB_RESADDR: snprintf(msg, sizeof(msg), "reserved addressing mode"); break;
        case SCB_BPT:     snprintf(msg, sizeof(msg), "BPT instruction"); break;
        default:          snprintf(msg, sizeof(msg), "exception %02X", (unsigned)vec); break;
    }
    fail(at, usp, msg);
}

/* Instructions that the MicroVAX II CPU leaves to software. vax_cpu.c executes the string ones. */
static bool is_emulated(uint8_t op) {
    switch (op) {
        case 0x0B:                                  /* CRC */
        case 0x29: case 0x2A: case 0x2B: case 0x2D: /* CMPC3 SCANC SPANC CMPC5 */
        case 0x2E: case 0x2F:                       /* MOVTC MOVTUC */
        case 0x39: case 0x3A: case 0x3B:            /* MATCHC LOCC SKPC */
            return true;
        default:
            return false;
    }
}

static bool is_decimal(uint8_t op) {
    return op == 0x08 || op == 0x09 || (op >= 0x20 && op <= 0x27) || (op >= 0x34 && op <= 0x38) ||
           op == 0xF8 || op == 0xF9;
}

static void run(void) {
    for (;;) {
        uint32_t pc = g_cpu.r[VAX_PC];
        const uint8_t *op = map(pc, 1, VAX_MODE_U, VAX_ACC_READ);
        if (g_limit && g_insns >= g_limit) {
            fflush(stdout);
            fprintf(stderr, "vaxrun: stopped at the limit of %llu instructions\n", (unsigned long long)g_limit);
            show_insn(pc);
            finish(EXIT_LIMIT);
        }
        if (op && is_decimal(*op)) fail(pc, g_cpu.r[VAX_SP], "decimal instruction, not in the MicroVAX II CPU");
        if (op && !g_emulated_ok && is_emulated(*op))
            fail(pc, g_cpu.r[VAX_SP], "instruction not in the MicroVAX II CPU (option -e allows it)");
        if (g_trace) show_insn(pc);
        vax_stop_reason_t stop = vax_cpu_step(&g_cpu);
        g_insns++;
        if (stop != VAX_STOP_NONE) fail(pc, g_cpu.r[VAX_SP], "CPU stopped");
        if (PSL_GET_CUR(g_cpu.psl) == VAX_MODE_K) kernel(pc);
    }
}

/* ------------------------------------------------------------------------- loading */

static uint32_t le32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void alloc_region(region_t *r, uint32_t base, uint32_t size, uint32_t cap) {
    r->base = base;
    r->size = size;
    r->ro_end = 0;
    r->cap = cap;
    r->mem = (uint8_t *)calloc(cap, 1);
    if (!r->mem) load_error("memory", "cannot allocate");
}

/* Returns the initial stack pointer (top of the stack); sets *entry */
static uint32_t load_aout(const char *path, const uint8_t *f, size_t len, uint32_t mem_size, uint32_t *entry) {
    uint32_t magic = le32(f), text = le32(f + 4), data = le32(f + 8), bss = le32(f + 12);
    uint32_t off = magic == 0413u ? BSD_PAGE : 32u;
    uint32_t data_at = text;
    if (magic == 0413u && ((text | data) % BSD_PAGE) != 0u) load_error(path, "0413 sizes are not multiples of 1024");
    if (magic == 0410u) data_at = (text + BSD_PAGE - 1u) & ~(BSD_PAGE - 1u);
    if ((uint64_t)off + text + data > len) load_error(path, "file is too short");
    if ((uint64_t)data_at + data + bss + BSD_PAGE > mem_size) load_error(path, "too large for the memory (see -m)");
    uint32_t end = data_at + data + bss;
    alloc_region(&g_low, 0, (end + BSD_PAGE - 1u) & ~(BSD_PAGE - 1u), mem_size);
    alloc_region(&g_stack, BSD_STACK_TOP - 0x80000u, 0x80000u, 0x80000u);
    memcpy(g_low.mem, f + off, text);
    memcpy(g_low.mem + data_at, f + off + text, data);
    if (magic != 0407u) g_low.ro_end = data_at;
    g_brk_min = data_at;
    g_brk_max = mem_size;
    *entry = le32(f + 20);
    return BSD_STACK_TOP;
}

/* Header, little-endian, 32 bytes: "SGVAX\0", u16 version 1, u32 load address, u32 entry,
 * u32 image size, u32 bss size, u32 stack size (0: 64 KB), u32 0. The image follows.
 * One flat writable memory: the program, its bss, the break, and the stack at the top. */
static uint32_t load_sgvax(const char *path, const uint8_t *f, size_t len, uint32_t mem_size, uint32_t *entry) {
    uint32_t load = le32(f + 8), size = le32(f + 16), bss = le32(f + 20), stack = le32(f + 24);
    if ((f[6] | f[7] << 8) != 1) load_error(path, "unknown SGVAX version");
    if (stack == 0u) stack = 0x10000u;
    if (size > len - 32u) load_error(path, "file is too short");
    if ((uint64_t)load + size + bss + stack > mem_size) load_error(path, "too large for the memory (see -m)");
    alloc_region(&g_low, load, mem_size - load, mem_size - load);
    memcpy(g_low.mem, f + 32, size);
    g_brk_min = load + size + bss;
    g_brk_max = mem_size - stack;
    *entry = le32(f + 12);
    return mem_size & ~3u;
}

/* argc, argv[], 0, envp[] (empty), 0, strings: as 4.3BSD leaves them */
static void push_args(uint32_t top, int argc, char **argv) {
    uint32_t bytes = 0;
    for (int i = 0; i < argc; i++) bytes += (uint32_t)strlen(argv[i]) + 1u;
    bytes = (bytes + 3u) & ~3u;
    uint32_t str = top - 4u - bytes, sp = str - 4u * ((uint32_t)argc + 3u);
    uint8_t *p = bytes < 0x8000u && argc < 0x1000 ? map(sp, top - sp, VAX_MODE_U, VAX_ACC_WRITE) : NULL;
    if (!p) load_error("arguments", "too long");
    put32(p, (uint32_t)argc);
    for (int i = 0; i < argc; i++) {
        uint32_t n = (uint32_t)strlen(argv[i]) + 1u;
        put32(p + 4u * ((uint32_t)i + 1u), str);
        memcpy(p + (str - sp), argv[i], n);
        str += n;
    }
    g_cpu.r[VAX_SP] = sp;
}

static uint8_t *read_file(const char *path, size_t *len) {
    FILE *fp = fopen(path, "rb");
    long n;
    if (!fp) load_error(path, "cannot open");
    if (fseek(fp, 0, SEEK_END) != 0 || (n = ftell(fp)) < 0 || fseek(fp, 0, SEEK_SET) != 0) load_error(path, "cannot read");
    uint8_t *buf = (uint8_t *)calloc((size_t)n + 32u, 1);
    if (!buf || fread(buf, 1, (size_t)n, fp) != (size_t)n) load_error(path, "cannot read");
    fclose(fp);
    *len = (size_t)n;
    return buf;
}

static void usage(void) {
    fputs("Usage: vaxrun [options] image [args...]\n"
          "  -n COUNT    Stop with status 124 after COUNT instructions\n"
          "  -m KB       Memory for program and data (default 4096)\n"
          "  -c          Print the number of instructions on stderr\n"
          "  -t          Print every instruction on stderr\n"
          "  -e          Allow the string instructions that a MicroVAX II emulates in software\n"
          "  -d ADDR:LEN Disassemble (hexadecimal) instead of running\n", stderr);
    exit(EXIT_LOAD);
}

int main(int argc, char **argv) {
    uint32_t mem_size = 4096u * 1024u, entry = 0, dis_at = 0, dis_len = 0;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        char *end;
        if (!strcmp(o, "-c")) g_count = true;
        else if (!strcmp(o, "-t")) g_trace = true;
        else if (!strcmp(o, "-e")) g_emulated_ok = true;
        else if (!strcmp(o, "-n") && v) { g_limit = strtoull(v, NULL, 0); i++; }
        else if (!strcmp(o, "-m") && v) {
            unsigned long kb = strtoul(v, NULL, 0);
            if (kb < 128u || kb > 1024u * 1024u) usage();
            mem_size = (uint32_t)kb * 1024u;
            i++;
        } else if (!strcmp(o, "-d") && v) {
            dis_at = (uint32_t)strtoul(v, &end, 16);
            dis_len = *end == ':' ? (uint32_t)strtoul(end + 1, NULL, 16) : 64u;
            i++;
        } else usage();
    }
    if (i >= argc) usage();

    size_t len;
    uint8_t *f = read_file(argv[i], &len);
    uint32_t top, magic = le32(f);
    vax_cpu_init(&g_cpu, &g_bus);
    if (len >= 32u && !memcmp(f, "SGVAX", 6)) top = load_sgvax(argv[i], f, len, mem_size, &entry);
    else if (len >= 32u && (magic == 0407u || magic == 0410u || magic == 0413u)) top = load_aout(argv[i], f, len, mem_size, &entry);
    else load_error(argv[i], "not an SGVAX image or a 4.3BSD a.out");
    free(f);

    g_cpu.psl = (VAX_MODE_U << PSL_CUR_SHIFT) | (VAX_MODE_U << PSL_PRV_SHIFT);
    if (dis_len) {
        for (uint32_t a = dis_at; a - dis_at < dis_len;) a += show_insn(a);
        return 0;
    }
    push_args(top, argc - i, argv + i);
    g_cpu.stk[VAX_MODE_K] = KERN_SP;
    g_cpu.r[VAX_PC] = entry + 2u; /* Past the entry mask, as the kernel does */
    for (int k = 0; k < MAX_FD; k++) g_fd[k] = k < 3 ? k : -1;
#ifdef _WIN32
    for (int k = 0; k < 3; k++) _setmode(k, _O_BINARY);
#endif
    run();
}
