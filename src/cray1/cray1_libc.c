/* cray1_libc.c — On-demand C99 runtime for sgcc --target=cray1 (MIT License)
 *
 * Parsed with sgcc_tokenize_needed(): only functions reachable from the user
 * program's undefined externals are compiled into the output .cry binary.
 */

typedef unsigned long size_t;
typedef long ssize_t;
typedef long ptrdiff_t;
typedef unsigned long uintptr_t;
typedef long intptr_t;
typedef unsigned long uint64_t;
typedef long int64_t;
typedef unsigned int uint32_t;
typedef char *va_list;

extern long __cray1_syscall(long sysno, long a1, long a2, long a3);
extern char __heap_start[];
extern int errno;

/* Forward declarations for internal calls */
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
size_t strlen(const char *s);
void *malloc(size_t size);
void free(void *ptr);
int putchar(int c);
double fabs(double x);
double copysign(double x, double y);
double ldexp(double x, int exp);
double trunc(double x);
double floor(double x);
double ceil(double x);
double round(double x);
double fmod(double x, double y);
double sqrt(double x);
double exp(double x);
double log(double x);
double log1p(double x);
double sin(double x);
double cos(double x);
double atan(double x);
double atan2(double y, double x);
double asin(double x);

/* ---- Process & FENV helpers ---- */

static unsigned int __c1_fpscr = 0u;

unsigned int __sgcc_get_fpscr(void) { return __c1_fpscr; }
void __sgcc_set_fpscr(unsigned int v) { __c1_fpscr = v; }

unsigned int __sgx_ms(void) {
    return (unsigned int)((unsigned long)__cray1_syscall(9, 0, 0, 0) / 1000UL);
}

void _Exit(int status) {
    __cray1_syscall(0, (long)status, 0, 0);
    for (;;) {}
}

void exit(int status) {
    __cray1_syscall(12, 1, 0, 0);
    __cray1_syscall(12, 2, 0, 0);
    __cray1_syscall(0, (long)status, 0, 0);
    for (;;) {}
}

void abort(void) {
    __cray1_syscall(12, 1, 0, 0);
    __cray1_syscall(12, 2, 0, 0);
    __cray1_syscall(0, 134, 0, 0);
    for (;;) {}
}

/* ---- String & Memory primitives ---- */

size_t strlen(const char *s) {
    const char *p = s;
    while (*p) p++;
    return (size_t)(p - s);
}

int strcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char *strcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++) != 0) {}
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = 0;
    return dst;
}

/* Copies ascending, a 64-bit word at a time once dst is aligned (shifting when src is not).
 * memmove relies on this being safe for overlapping buffers with dst below src. */
void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (n >= 16) {
        while ((uintptr_t)d & 7) { *d++ = *s++; n--; }
        unsigned long *dw = (unsigned long *)d;
        size_t off = (uintptr_t)s & 7;
        const unsigned long *sw = (const unsigned long *)(s - off);
        if (off == 0) {
            for (; n >= 8; n -= 8) *dw++ = *sw++;
            s = (const unsigned char *)sw;
        } else {
            int k = (int)off * 8;
            unsigned long a = *sw++;
            for (; n >= 8; n -= 8) {
                unsigned long b = *sw++;
                *dw++ = (a << k) | (b >> (64 - k));
                a = b;
            }
            s = (const unsigned char *)sw - 8 + off;
        }
        d = (unsigned char *)dw;
    }
    for (; n > 0; n--) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if ((uintptr_t)d - (uintptr_t)s >= n) return memcpy(dst, src, n);
    d += n;
    s += n;
    if (n >= 16 && (((uintptr_t)d ^ (uintptr_t)s) & 7) == 0) {
        while ((uintptr_t)d & 7) { *--d = *--s; n--; }
        for (; n >= 8; n -= 8) {
            d -= 8;
            s -= 8;
            *(unsigned long *)d = *(const unsigned long *)s;
        }
    }
    for (; n > 0; n--) *--d = *--s;
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    unsigned char v = (unsigned char)c;
    for (size_t i = 0; i < n; i++) d[i] = v;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    for (size_t i = 0; i < n; i++) {
        if (pa[i] != pb[i]) return (int)pa[i] - (int)pb[i];
    }
    return 0;
}

/* ---- Heap allocator (SYS_GETMEM = 10, __heap_start) ---- */

typedef struct __c1_hblk {
    size_t size;
    int is_free;
    int _pad;
    struct __c1_hblk *next;
} __c1_hblk_t;

static __c1_hblk_t *__c1_heap_head = (void *)0;
static uintptr_t __c1_heap_brk = 0;
static uintptr_t __c1_heap_max = 0;

static void __c1_heap_init(void) {
    if (__c1_heap_brk != 0) return;
    uintptr_t start = ((uintptr_t)__heap_start + 15UL) & ~7UL;
    unsigned long total = (unsigned long)__cray1_syscall(10, 0, 0, 0);
    __c1_heap_brk = start;
    __c1_heap_max = (total > 65536UL) ? (uintptr_t)(total - 65536UL) : start;
}

void *malloc(size_t size) {
    if (size == 0) size = 8;
    size = (size + 7UL) & ~7UL;
    __c1_heap_init();
    __c1_hblk_t *prev = (void *)0;
    __c1_hblk_t *cur = __c1_heap_head;
    while (cur) {
        if (cur->is_free && cur->size >= size) {
            if (cur->size >= size + sizeof(__c1_hblk_t) + 16UL) {
                __c1_hblk_t *sp = (__c1_hblk_t *)((char *)(cur + 1) + size);
                sp->size = cur->size - size - sizeof(__c1_hblk_t);
                sp->is_free = 1;
                sp->next = cur->next;
                cur->size = size;
                cur->next = sp;
            }
            cur->is_free = 0;
            return (void *)(cur + 1);
        }
        prev = cur;
        cur = cur->next;
    }
    size_t need = sizeof(__c1_hblk_t) + size;
    if (__c1_heap_brk + need > __c1_heap_max) {
        errno = 12;
        return (void *)0;
    }
    __c1_hblk_t *blk = (__c1_hblk_t *)__c1_heap_brk;
    __c1_heap_brk += need;
    blk->size = size;
    blk->is_free = 0;
    blk->next = (void *)0;
    if (prev) prev->next = blk;
    else __c1_heap_head = blk;
    return (void *)(blk + 1);
}

void free(void *ptr) {
    if (!ptr) return;
    __c1_hblk_t *blk = ((__c1_hblk_t *)ptr) - 1;
    blk->is_free = 1;
    __c1_hblk_t *cur = __c1_heap_head;
    while (cur && cur->next) {
        if (cur->is_free && cur->next->is_free &&
            (char *)(cur + 1) + cur->size == (char *)cur->next) {
            cur->size += sizeof(__c1_hblk_t) + cur->next->size;
            cur->next = cur->next->next;
        } else {
            cur = cur->next;
        }
    }
}

void *calloc(size_t nm, size_t sz) {
    if (nm != 0 && sz > (18446744073709551615UL / nm)) {
        errno = 12;
        return (void *)0;
    }
    size_t total = nm * sz;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *ptr, size_t size) {
    if (!ptr) return malloc(size);
    if (size == 0) { free(ptr); return (void *)0; }
    __c1_hblk_t *blk = ((__c1_hblk_t *)ptr) - 1;
    if (blk->size >= size) return ptr;
    void *np = malloc(size);
    if (!np) return (void *)0;
    memcpy(np, ptr, blk->size);
    free(ptr);
    return np;
}

/* ---- File I/O bridge (CRAY1_SYS_OPEN/READ/WRITE/CLOSE/REMOVE/RENAME) ---- */

int __sgx_read_file(const char *path, void *dst, unsigned int max, unsigned int *got) {
    if (got) *got = 0;
    long fd = __cray1_syscall(3, (long)path, 1, 0); /* CRAY1_O_RDONLY = 1 */
    if (fd < 0) return -1;
    unsigned int total = 0;
    char *p = (char *)dst;
    while (total < max) {
        long r = __cray1_syscall(1, fd, (long)(p + total), (long)(max - total));
        if (r < 0) {
            __cray1_syscall(4, fd, 0, 0);
            if (got) *got = total;
            return -2;
        }
        if (r == 0) break;
        total += (unsigned int)r;
    }
    __cray1_syscall(4, fd, 0, 0);
    if (got) *got = total;
    return 0;
}

int __sgx_write_file(const char *path, const void *src, unsigned int len) {
    long fd = __cray1_syscall(3, (long)path, 14, 0); /* WRONLY(2)|CREAT(4)|TRUNC(8) */
    if (fd < 0) return -1;
    unsigned int done = 0;
    const char *p = (const char *)src;
    while (done < len) {
        long w = __cray1_syscall(2, fd, (long)(p + done), (long)(len - done));
        if (w <= 0) {
            __cray1_syscall(4, fd, 0, 0);
            return -1;
        }
        done += (unsigned int)w;
    }
    __cray1_syscall(4, fd, 0, 0);
    return 0;
}

int remove(const char *path) {
    return (__cray1_syscall(6, (long)path, 0, 0) < 0) ? -1 : 0;
}

int rename(const char *from, const char *to) {
    return (__cray1_syscall(7, (long)from, (long)to, 0) < 0) ? -1 : 0;
}

/* ---- Console I/O & vsnprintf ---- */

int putchar(int c) {
    unsigned char ch = (unsigned char)c;
    long w = __cray1_syscall(2, 1, (long)&ch, 1);
    return (w == 1) ? (int)ch : -1;
}

int puts(const char *s) {
    if (!s) s = "(null)";
    size_t len = strlen(s);
    if (len > 0) {
        if (__cray1_syscall(2, 1, (long)s, (long)len) < 0) return -1;
    }
    unsigned char nl = '\n';
    return (__cray1_syscall(2, 1, (long)&nl, 1) == 1) ? 0 : -1;
}

int putint(int v) {
    char buf[24];
    int i = 0;
    unsigned int u = (v < 0) ? (unsigned int)(-(long)v) : (unsigned int)v;
    if (u == 0) buf[i++] = '0';
    while (u > 0) { buf[i++] = (char)('0' + (u % 10u)); u /= 10u; }
    if (v < 0) putchar('-');
    while (i > 0) putchar((unsigned char)buf[--i]);
    return 0;
}

static uint64_t __c1_d2u(double d) {
    union { double d; uint64_t u; } x;
    x.d = d;
    return x.u;
}

static double __c1_u2d(uint64_t bits) {
    union { double d; uint64_t u; } x;
    x.u = bits;
    return x.d;
}

static int __c1_fpcls(double x) {
    uint64_t u = __c1_d2u(x);
    uint64_t mag = u & 0x7FFFFFFFFFFFFFFFUL;
    if (mag == 0UL) return 2; /* ZERO */
    if (((u >> 48) & 0x7FFFUL) == 0x7FFFUL) {
        return ((u & 0x0000FFFFFFFFFFFFUL) == 0x0000FFFFFFFFFFFFUL) ? 1 : 0; /* INF : NAN */
    }
    return 4; /* NORMAL */
}

static void __c1_fmt_put(char *buf, size_t n, size_t *pos, char c) {
    if (buf && (*pos + 1UL < n)) buf[*pos] = c;
    (*pos)++;
}

static void __c1_fmt_pad(char *buf, size_t n, size_t *pos, char c, int cnt) {
    for (int i = 0; i < cnt; i++) __c1_fmt_put(buf, n, pos, c);
}

static int __c1_fmt_uint(char *tmp, unsigned long v, int base, int upper) {
    const char *digs = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int len = 0;
    if (v == 0UL) { tmp[len++] = '0'; return len; }
    while (v > 0UL) {
        tmp[len++] = digs[v % (unsigned long)base];
        v /= (unsigned long)base;
    }
    for (int i = 0; i < len / 2; i++) {
        char t = tmp[i]; tmp[i] = tmp[len - 1 - i]; tmp[len - 1 - i] = t;
    }
    return len;
}

static int __c1_fmt_float(char *out, double val, char spec, int prec, int alt, int upper) {
    int cls = __c1_fpcls(val);
    int neg = (int)((__c1_d2u(val) >> 63) & 1UL);
    int p = 0;
    if (cls == 0) {
        const char *s = upper ? "NAN" : "nan";
        while (*s) out[p++] = *s++;
        out[p] = 0;
        return p;
    }
    if (cls == 1) {
        const char *s = upper ? "INF" : "inf";
        while (*s) out[p++] = *s++;
        out[p] = 0;
        return p;
    }
    double v = neg ? -val : val;
    if (prec < 0) prec = 6;
    if (prec > 18) prec = 18;

    char mode = spec;
    if (mode == 'G') mode = 'g';
    if (mode == 'E') mode = 'e';
    if (mode == 'F') mode = 'f';

    int exp10 = 0;
    double norm = v;
    if (v != 0.0) {
        while (norm >= 1e16) { norm *= 1e-16; exp10 += 16; }
        while (norm < 1e-16) { norm *= 1e16; exp10 -= 16; }
        while (norm >= 10.0) { norm *= 0.1; exp10++; }
        while (norm < 1.0)   { norm *= 10.0; exp10--; }
    }

    int trim_zeros = 0;
    if (mode == 'g') {
        if (prec == 0) prec = 1;
        if (exp10 < -4 || exp10 >= prec) {
            mode = 'e';
            prec = prec - 1;
        } else {
            mode = 'f';
            prec = prec - 1 - exp10;
            if (prec < 0) prec = 0;
        }
        trim_zeros = !alt;
    }

    if (mode == 'e') {
        double rnd = 0.5;
        for (int i = 0; i < prec; i++) rnd *= 0.1;
        double nv = norm + rnd;
        if (nv >= 10.0) { nv *= 0.1; exp10++; }
        int d0 = (int)nv;
        if (d0 > 9) d0 = 9;
        out[p++] = (char)('0' + d0);
        double frac = nv - (double)d0;
        if (prec > 0 || alt) out[p++] = '.';
        for (int i = 0; i < prec; i++) {
            frac *= 10.0;
            int d = (int)frac;
            if (d < 0) d = 0;
            if (d > 9) d = 9;
            out[p++] = (char)('0' + d);
            frac -= (double)d;
        }
        if (trim_zeros && prec > 0) {
            while (p > 0 && out[p - 1] == '0') p--;
            if (p > 0 && out[p - 1] == '.') p--;
        }
        out[p++] = upper ? 'E' : 'e';
        out[p++] = (exp10 < 0) ? '-' : '+';
        int ae = (exp10 < 0) ? -exp10 : exp10;
        if (ae >= 100) out[p++] = (char)('0' + (ae / 100) % 10);
        out[p++] = (char)('0' + (ae / 10) % 10);
        out[p++] = (char)('0' + (ae % 10));
        out[p] = 0;
        return p;
    }

    /* Fixed-point 'f' */
    double rnd = 0.5;
    for (int i = 0; i < prec; i++) rnd *= 0.1;
    double vv = v + rnd;
    if (vv >= 1e18) {
        /* Large values: scale using exponent */
        double s = norm;
        int e = exp10;
        for (int i = 0; i <= e; i++) {
            int d = (i < 16) ? (int)s : 0;
            if (d > 9) d = 9;
            out[p++] = (char)('0' + d);
            if (i < 16) s = (s - (double)d) * 10.0;
        }
        if (prec > 0 || alt) {
            out[p++] = '.';
            for (int i = 0; i < prec; i++) out[p++] = '0';
        }
    } else {
        unsigned long ip = (unsigned long)vv;
        double frac = vv - (double)ip;
        char ibuf[24];
        int ilen = __c1_fmt_uint(ibuf, ip, 10, 0);
        for (int i = 0; i < ilen; i++) out[p++] = ibuf[i];
        if (prec > 0 || alt) out[p++] = '.';
        for (int i = 0; i < prec; i++) {
            frac *= 10.0;
            int d = (int)frac;
            if (d < 0) d = 0;
            if (d > 9) d = 9;
            out[p++] = (char)('0' + d);
            frac -= (double)d;
        }
    }
    if (trim_zeros && prec > 0) {
        while (p > 0 && out[p - 1] == '0') p--;
        if (p > 0 && out[p - 1] == '.') p--;
    }
    out[p] = 0;
    return p;
}

int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap) {
    size_t pos = 0;
    const char *p = fmt;
    while (*p) {
        if (*p != '%') {
            __c1_fmt_put(buf, n, &pos, *p++);
            continue;
        }
        p++;
        if (*p == '%') {
            __c1_fmt_put(buf, n, &pos, '%');
            p++;
            continue;
        }
        int fl_left = 0, fl_plus = 0, fl_space = 0, fl_zero = 0, fl_alt = 0;
        for (;;) {
            if (*p == '-') { fl_left = 1; p++; }
            else if (*p == '+') { fl_plus = 1; p++; }
            else if (*p == ' ') { fl_space = 1; p++; }
            else if (*p == '0') { fl_zero = 1; p++; }
            else if (*p == '#') { fl_alt = 1; p++; }
            else break;
        }
        int width = 0;
        if (*p == '*') {
            width = __builtin_va_arg(ap, int);
            if (width < 0) { fl_left = 1; width = -width; }
            p++;
        } else {
            while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        }
        int prec = -1;
        if (*p == '.') {
            p++;
            if (*p == '*') {
                prec = __builtin_va_arg(ap, int);
                if (prec < 0) prec = -1;
                p++;
            } else {
                prec = 0;
                while (*p >= '0' && *p <= '9') { prec = prec * 10 + (*p - '0'); p++; }
            }
        }
        int lenmod = 0; /* 0=int, 1=l/ll/z/t/j, 2=h, 3=hh */
        if (*p == 'l') {
            p++;
            if (*p == 'l') p++;
            lenmod = 1;
        } else if (*p == 'h') {
            p++;
            if (*p == 'h') { p++; lenmod = 3; }
            else lenmod = 2;
        } else if (*p == 'z' || *p == 't' || *p == 'j') {
            p++;
            lenmod = 1;
        } else if (*p == 'L') {
            p++;
        }
        char sp = *p;
        if (!sp) break;
        p++;

        if (sp == 'c') {
            char ch = (char)__builtin_va_arg(ap, int);
            if (!fl_left && width > 1) __c1_fmt_pad(buf, n, &pos, ' ', width - 1);
            __c1_fmt_put(buf, n, &pos, ch);
            if (fl_left && width > 1) __c1_fmt_pad(buf, n, &pos, ' ', width - 1);
        } else if (sp == 's') {
            const char *s = __builtin_va_arg(ap, const char *);
            if (!s) s = "(null)";
            int slen = 0;
            while (s[slen] && (prec < 0 || slen < prec)) slen++;
            if (!fl_left && width > slen) __c1_fmt_pad(buf, n, &pos, ' ', width - slen);
            for (int i = 0; i < slen; i++) __c1_fmt_put(buf, n, &pos, s[i]);
            if (fl_left && width > slen) __c1_fmt_pad(buf, n, &pos, ' ', width - slen);
        } else if (sp == 'n') {
            int *np = __builtin_va_arg(ap, int *);
            if (np) *np = (int)pos;
        } else if (sp == 'd' || sp == 'i' || sp == 'u' || sp == 'o' ||
                   sp == 'x' || sp == 'X' || sp == 'p') {
            int is_signed = (sp == 'd' || sp == 'i');
            int base = (sp == 'o') ? 8 : ((sp == 'x' || sp == 'X' || sp == 'p') ? 16 : 10);
            int upper = (sp == 'X');
            unsigned long uv = 0;
            char sign = 0;
            if (sp == 'p') {
                uv = (unsigned long)__builtin_va_arg(ap, void *);
                fl_alt = 1;
            } else if (is_signed) {
                long sv = (lenmod == 1) ? __builtin_va_arg(ap, long)
                                        : (long)__builtin_va_arg(ap, int);
                if (lenmod == 2) sv = (short)sv;
                else if (lenmod == 3) sv = (signed char)sv;
                if (sv < 0) { sign = '-'; uv = (unsigned long)(-(sv + 1L)) + 1UL; }
                else {
                    if (fl_plus) sign = '+';
                    else if (fl_space) sign = ' ';
                    uv = (unsigned long)sv;
                }
            } else {
                uv = (lenmod == 1) ? __builtin_va_arg(ap, unsigned long)
                                   : (unsigned long)__builtin_va_arg(ap, unsigned int);
                if (lenmod == 2) uv = (unsigned short)uv;
                else if (lenmod == 3) uv = (unsigned char)uv;
            }
            char tmp[32];
            int dlen = (prec == 0 && uv == 0UL) ? 0 : __c1_fmt_uint(tmp, uv, base, upper);
            const char *pfx = "";
            int pfx_len = 0;
            if (fl_alt && (uv != 0UL || sp == 'p')) {
                if (base == 16) { pfx = upper ? "0X" : "0x"; pfx_len = 2; }
                else if (base == 8 && (dlen == 0 || tmp[0] != '0')) { pfx = "0"; pfx_len = 1; }
            }
            int zpad = (prec > dlen) ? (prec - dlen) : 0;
            int total = (sign ? 1 : 0) + pfx_len + zpad + dlen;
            int spad = (width > total) ? (width - total) : 0;
            if (!fl_left && (!fl_zero || prec >= 0)) __c1_fmt_pad(buf, n, &pos, ' ', spad);
            if (sign) __c1_fmt_put(buf, n, &pos, sign);
            for (int i = 0; i < pfx_len; i++) __c1_fmt_put(buf, n, &pos, pfx[i]);
            if (!fl_left && fl_zero && prec < 0) __c1_fmt_pad(buf, n, &pos, '0', spad);
            __c1_fmt_pad(buf, n, &pos, '0', zpad);
            for (int i = 0; i < dlen; i++) __c1_fmt_put(buf, n, &pos, tmp[i]);
            if (fl_left) __c1_fmt_pad(buf, n, &pos, ' ', spad);
        } else if (sp == 'f' || sp == 'F' || sp == 'e' || sp == 'E' || sp == 'g' || sp == 'G') {
            double dv = __builtin_va_arg(ap, double);
            int neg = (int)((__c1_d2u(dv) >> 63) & 1UL);
            int cls = __c1_fpcls(dv);
            char sign = 0;
            if (cls != 0) {
                if (neg) sign = '-';
                else if (fl_plus) sign = '+';
                else if (fl_space) sign = ' ';
            }
            char fbuf[400];
            int flen = __c1_fmt_float(fbuf, dv, sp, prec, fl_alt,
                                      (sp == 'F' || sp == 'E' || sp == 'G'));
            int total = (sign ? 1 : 0) + flen;
            int spad = (width > total) ? (width - total) : 0;
            int use_zero = fl_zero && !fl_left && cls >= 2;
            if (!fl_left && !use_zero) __c1_fmt_pad(buf, n, &pos, ' ', spad);
            if (sign) __c1_fmt_put(buf, n, &pos, sign);
            if (use_zero) __c1_fmt_pad(buf, n, &pos, '0', spad);
            for (int i = 0; i < flen; i++) __c1_fmt_put(buf, n, &pos, fbuf[i]);
            if (fl_left) __c1_fmt_pad(buf, n, &pos, ' ', spad);
        }
    }
    if (buf && n > 0UL) {
        buf[(pos < n) ? pos : (n - 1UL)] = '\0';
    }
    return (int)pos;
}

/* ---- Cray-1 Native 64-bit FP Elementary Math (<math.h>) ---- */

static double __c1_inf(void) { return __c1_u2d(0x7FFFFFFFFFFFFFFFUL); }
static double __c1_nan(void) { return __c1_u2d(0x7FFF800000000001UL); }

static double __c1_frexp(double value, int *eout) {
    int cls = __c1_fpcls(value);
    if (cls != 4) {
        if (eout) *eout = 0;
        return value;
    }
    uint64_t u = __c1_d2u(value);
    int raw_exp = (int)((u >> 48) & 0x7FFFUL);
    if (eout) *eout = raw_exp - 0x4000;
    return __c1_u2d((u & ((1UL << 63) | 0x0000FFFFFFFFFFFFUL)) | (0x4000UL << 48));
}

double fabs(double x) { return __c1_u2d(__c1_d2u(x) & 0x7FFFFFFFFFFFFFFFUL); }
float fabsf(float x)  { return (float)fabs((double)x); }

double copysign(double x, double y) {
    return __c1_u2d((__c1_d2u(x) & 0x7FFFFFFFFFFFFFFFUL) | (__c1_d2u(y) & (1UL << 63)));
}

double ldexp(double x, int exp) {
    if (__c1_fpcls(x) != 4 || exp == 0) return x;
    uint64_t u = __c1_d2u(x);
    long nexp = (long)((u >> 48) & 0x7FFFUL) + (long)exp;
    uint64_t sign = u & (1UL << 63);
    if (nexp <= 0L) return __c1_u2d(sign);
    if (nexp >= 0x7FFFL) { errno = 34; return __c1_u2d(sign | 0x7FFFFFFFFFFFFFFFUL); }
    return __c1_u2d(sign | ((uint64_t)nexp << 48) | (u & 0x0000FFFFFFFFFFFFUL));
}

double trunc(double x) {
    if (__c1_fpcls(x) < 2) return x;
    if (fabs(x) >= 281474976710656.0) return x;
    long i = (long)x;
    double r = (double)i;
    return (r == 0.0) ? copysign(0.0, x) : r;
}

double floor(double x) {
    if (__c1_fpcls(x) < 2) return x;
    double t = trunc(x);
    return (x < t) ? (t - 1.0) : t;
}

double ceil(double x) {
    if (__c1_fpcls(x) < 2) return x;
    double t = trunc(x);
    return (x > t) ? (t + 1.0) : t;
}

double round(double x) {
    if (__c1_fpcls(x) < 2) return x;
    return (x >= 0.0) ? floor(x + 0.5) : ceil(x - 0.5);
}

double fmod(double x, double y) {
    if (__c1_fpcls(x) < 2 || __c1_fpcls(y) == 0 || y == 0.0) {
        errno = 33;
        return __c1_nan();
    }
    if (__c1_fpcls(y) == 1) return x;
    double ax = fabs(x), ay = fabs(y);
    if (ax < ay) return x;
    double q = trunc(ax / ay);
    double r = ax - q * ay;
    while (r >= ay) r -= ay;
    while (r < 0.0) r += ay;
    return copysign(r, x);
}

double remainder(double x, double y) {
    if (__c1_fpcls(x) < 2 || __c1_fpcls(y) == 0 || y == 0.0) {
        errno = 33;
        return __c1_nan();
    }
    double q = round(x / y);
    return x - q * y;
}

double fma(double x, double y, double z) { return x * y + z; }

double sqrt(double x) {
    int cls = __c1_fpcls(x);
    if (cls == 0) return x;
    if (x < 0.0) { errno = 33; return __c1_nan(); }
    if (x == 0.0 || cls == 1) return x;
    int e = 0;
    double m = __c1_frexp(x, &e);
    if (e & 1) { m *= 2.0; e -= 1; }
    double g = 0.5 * (m + 1.0);
    for (int i = 0; i < 8; i++) g = 0.5 * (g + m / g);
    return ldexp(g, e / 2);
}

float sqrtf(float x) { return (float)sqrt((double)x); }

double cbrt(double x) {
    if (__c1_fpcls(x) < 2 || x == 0.0) return x;
    int neg = (x < 0.0);
    double ax = neg ? -x : x;
    int e = 0;
    double m = __c1_frexp(ax, &e);
    int rem = e % 3;
    if (rem < 0) rem += 3;
    if (rem == 1) { m *= 2.0; e -= 1; }
    else if (rem == 2) { m *= 4.0; e -= 2; }
    double g = 1.0;
    for (int i = 0; i < 10; i++) g = (2.0 * g + m / (g * g)) / 3.0;
    double r = ldexp(g, e / 3);
    return neg ? -r : r;
}

double hypot(double x, double y) {
    if (__c1_fpcls(x) == 1 || __c1_fpcls(y) == 1) return __c1_inf();
    if (__c1_fpcls(x) == 0 || __c1_fpcls(y) == 0) return __c1_nan();
    double ax = fabs(x), ay = fabs(y);
    if (ax < ay) { double t = ax; ax = ay; ay = t; }
    if (ax == 0.0) return 0.0;
    double r = ay / ax;
    return ax * sqrt(1.0 + r * r);
}

double exp(double x) {
    if (__c1_fpcls(x) == 0) return x;
    if (x > 709.0) { errno = 34; return __c1_inf(); }
    if (x < -709.0) return 0.0;
    double ln2 = 0.69314718055994530942;
    int k = (int)round(x / ln2);
    double r = x - (double)k * ln2;
    double sum = 1.0, term = 1.0;
    for (int i = 1; i <= 18; i++) {
        term *= r / (double)i;
        sum += term;
    }
    return ldexp(sum, k);
}

double exp2(double x) { return exp(x * 0.69314718055994530942); }

double expm1(double x) {
    if (fabs(x) < 1e-4) {
        double sum = x, term = x;
        for (int i = 2; i <= 10; i++) {
            term *= x / (double)i;
            sum += term;
        }
        return sum;
    }
    return exp(x) - 1.0;
}

double log(double x) {
    int cls = __c1_fpcls(x);
    if (cls == 0) return x;
    if (x < 0.0) { errno = 33; return __c1_nan(); }
    if (x == 0.0) { errno = 34; return -__c1_inf(); }
    if (cls == 1) return __c1_inf();
    int e = 0;
    double m = __c1_frexp(x, &e);
    if (m < 0.70710678118654752440) { m *= 2.0; e -= 1; }
    double t = (m - 1.0) / (m + 1.0);
    double t2 = t * t;
    double sum = t, cur = t;
    for (int k = 3; k <= 21; k += 2) {
        cur *= t2;
        sum += cur / (double)k;
    }
    return 2.0 * sum + (double)e * 0.69314718055994530942;
}

double log2(double x)  { return log(x) / 0.69314718055994530942; }
double log10(double x) { return log(x) / 2.30258509299404568402; }

double log1p(double x) {
    if (fabs(x) < 1e-4) {
        double sum = x, cur = x;
        for (int k = 2; k <= 12; k++) {
            cur *= -x;
            sum += cur / (double)k;
        }
        return sum;
    }
    return log(1.0 + x);
}

double pow(double x, double y) {
    if (y == 0.0 || x == 1.0) return 1.0;
    if (__c1_fpcls(x) == 0 || __c1_fpcls(y) == 0) return __c1_nan();
    if (x == 0.0) {
        if (y < 0.0) { errno = 34; return __c1_inf(); }
        return 0.0;
    }
    double yi = trunc(y);
    if (y == yi && fabs(y) <= 1e9) {
        long e = (long)yi;
        int neg_e = (e < 0L);
        unsigned long ue = neg_e ? (unsigned long)(-e) : (unsigned long)e;
        double r = 1.0, b = x;
        while (ue > 0UL) {
            if (ue & 1UL) r *= b;
            b *= b;
            ue >>= 1;
        }
        return neg_e ? (1.0 / r) : r;
    }
    if (x < 0.0) { errno = 33; return __c1_nan(); }
    return exp(y * log(x));
}

static void __c1_sincos_red(double x, int *q, double *r) {
    double pi2 = 1.57079632679489661923;
    double kf = round(x / pi2);
    *r = x - kf * pi2;
    *q = (int)((long)kf & 3L);
}

static double __c1_sin_poly(double r) {
    double r2 = r * r, sum = r, term = r;
    for (int k = 1; k <= 9; k++) {
        term *= -r2 / (double)((2 * k) * (2 * k + 1));
        sum += term;
    }
    return sum;
}

static double __c1_cos_poly(double r) {
    double r2 = r * r, sum = 1.0, term = 1.0;
    for (int k = 1; k <= 9; k++) {
        term *= -r2 / (double)((2 * k - 1) * (2 * k));
        sum += term;
    }
    return sum;
}

double sin(double x) {
    if (__c1_fpcls(x) < 2) { errno = 33; return __c1_nan(); }
    int q = 0; double r = 0.0;
    __c1_sincos_red(x, &q, &r);
    if (q == 0) return  __c1_sin_poly(r);
    if (q == 1) return  __c1_cos_poly(r);
    if (q == 2) return -__c1_sin_poly(r);
    return -__c1_cos_poly(r);
}

double cos(double x) {
    if (__c1_fpcls(x) < 2) { errno = 33; return __c1_nan(); }
    int q = 0; double r = 0.0;
    __c1_sincos_red(x, &q, &r);
    if (q == 0) return  __c1_cos_poly(r);
    if (q == 1) return -__c1_sin_poly(r);
    if (q == 2) return -__c1_cos_poly(r);
    return  __c1_sin_poly(r);
}

double tan(double x) { return sin(x) / cos(x); }

double atan(double x) {
    int cls = __c1_fpcls(x);
    if (cls == 0) return x;
    if (cls == 1) return (x > 0.0) ? 1.57079632679489661923 : -1.57079632679489661923;
    int neg = (x < 0.0);
    double ax = neg ? -x : x;
    int inv = 0, red = 0;
    if (ax > 1.0) { ax = 1.0 / ax; inv = 1; }
    if (ax > 0.2679491924311227) {
        double s3 = 1.73205080756887729353;
        ax = (ax * s3 - 1.0) / (ax + s3);
        red = 1;
    }
    double a2 = ax * ax, sum = ax, cur = ax;
    for (int k = 3; k <= 25; k += 2) {
        cur *= -a2;
        sum += cur / (double)k;
    }
    if (red) sum += 0.52359877559829887308;
    if (inv) sum = 1.57079632679489661923 - sum;
    return neg ? -sum : sum;
}

double atan2(double y, double x) {
    if (__c1_fpcls(x) == 0 || __c1_fpcls(y) == 0) return __c1_nan();
    double pi = 3.14159265358979323846;
    if (x > 0.0) return atan(y / x);
    if (x < 0.0) return (y >= 0.0) ? (atan(y / x) + pi) : (atan(y / x) - pi);
    if (y > 0.0) return pi * 0.5;
    if (y < 0.0) return -pi * 0.5;
    return 0.0;
}

double asin(double x) {
    if (__c1_fpcls(x) == 0) return x;
    if (x < -1.0 || x > 1.0) { errno = 33; return __c1_nan(); }
    return atan2(x, sqrt(1.0 - x * x));
}

double acos(double x) {
    if (__c1_fpcls(x) == 0) return x;
    if (x < -1.0 || x > 1.0) { errno = 33; return __c1_nan(); }
    return 1.57079632679489661923 - asin(x);
}

double sinh(double x) {
    if (__c1_fpcls(x) < 2) return x;
    if (fabs(x) < 1e-4) return x + (x * x * x) / 6.0;
    double ex = exp(x);
    return 0.5 * (ex - 1.0 / ex);
}

double cosh(double x) {
    if (__c1_fpcls(x) < 2) return fabs(x);
    double ex = exp(fabs(x));
    return 0.5 * (ex + 1.0 / ex);
}

double tanh(double x) {
    if (__c1_fpcls(x) == 0) return x;
    if (x > 20.0) return 1.0;
    if (x < -20.0) return -1.0;
    double e2 = exp(2.0 * x);
    return (e2 - 1.0) / (e2 + 1.0);
}

double asinh(double x) {
    if (__c1_fpcls(x) < 2) return x;
    int neg = (x < 0.0);
    double ax = neg ? -x : x;
    double r = log1p(ax + ax * ax / (1.0 + sqrt(1.0 + ax * ax)));
    return neg ? -r : r;
}

double acosh(double x) {
    int cls = __c1_fpcls(x);
    if (cls == 0) return x;
    if (x < 1.0) { errno = 33; return __c1_nan(); }
    if (cls == 1) return __c1_inf();
    return log(x + sqrt(x * x - 1.0));
}

double atanh(double x) {
    if (__c1_fpcls(x) == 0) return x;
    if (fabs(x) > 1.0) { errno = 33; return __c1_nan(); }
    if (x == 1.0)  { errno = 34; return __c1_inf(); }
    if (x == -1.0) { errno = 34; return -__c1_inf(); }
    return 0.5 * log1p(2.0 * x / (1.0 - x));
}
