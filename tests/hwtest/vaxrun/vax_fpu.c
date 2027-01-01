/*
 * vax_fpu.c - MicroVAX II (78132 FPU) F-float, D-float, and G-float Engine
 *
 * VAX floating-point formats use middle-endian 16-bit word order:
 * - F-float (32-bit): W0 = [S(15) | exp(14:7, bias 128) | frac22..16(6:0)]
 *                     W1 = [frac15..0]
 * - D-float (64-bit): W0 = [S(15) | exp(14:7, bias 128) | frac54..48(6:0)]
 *                     W1 = [frac47..32], W2 = [frac31..16], W3 = [frac15..0]
 * - G-float (64-bit): W0 = [S(15) | exp(14:4, bias 1024) | frac51..48(3:0)]
 *                     W1 = [frac47..32], W2 = [frac31..16], W3 = [frac15..0]
 *
 * The instructions use the integer routines at the end of this file: a double has 53 fraction
 * bits, D-float needs 56. The double conversions are for the monitor and the demos.
 */
#include "vax_cpu.h"
#include <math.h>

bool vax_f_is_resop(uint32_t f) {
    /* Sign == 1 and Exponent == 0 is a Reserved Operand */
    return (f & 0x0000FF80u) == 0x00008000u;
}

bool vax_d_is_resop(uint64_t d) {
    return (d & 0x0000FF80ull) == 0x00008000ull;
}

bool vax_g_is_resop(uint64_t g) {
    return (g & 0x0000FFF0ull) == 0x00008000ull;
}

uint32_t vax_lit_to_f(uint8_t lit) {
    return (uint32_t)(0x4000u | (((uint32_t)(lit & 0x3Fu)) << 4));
}

uint64_t vax_lit_to_d(uint8_t lit) {
    return (uint64_t)vax_lit_to_f(lit);
}

uint64_t vax_lit_to_g(uint8_t lit) {
    return (uint64_t)(0x4000u | (((uint32_t)(lit & 0x3Fu)) << 1));
}

double vax_f_to_double(uint32_t f) {
    uint32_t w0 = f & 0xFFFFu;
    uint32_t w1 = (f >> 16) & 0xFFFFu;
    int exp = (int)((w0 >> 7) & 0xFFu);
    if (exp == 0) return 0.0;
    int sign = (int)((w0 >> 15) & 1u);
    uint32_t frac = ((w0 & 0x7Fu) << 16) | w1;
    double mant = 0.5 + (double)frac / 16777216.0; /* 2^24 */
    double val = ldexp(mant, exp - 128);
    return sign ? -val : val;
}

uint32_t vax_double_to_f(double v, uint32_t *flags_out, bool *ovf, bool *und) {
    if (ovf) *ovf = false;
    if (und) *und = false;
    if (v == 0.0) {
        if (flags_out) *flags_out = PSL_Z;
        return 0u;
    }
    int sign = (v < 0.0) ? 1 : 0;
    double av = sign ? -v : v;
    int exp = 0;
    double mant = frexp(av, &exp); /* mant in [0.5, 1.0), av = mant * 2^exp */

    /* Round to 24-bit mantissa (0.5 + frac/2^24) */
    uint64_t scaled = (uint64_t)floor((mant - 0.5) * 16777216.0 + 0.5);
    if (scaled >= 8388608ull) { /* 2^23 overflow into next exponent */
        scaled = 0;
        exp++;
    }
    int biased = exp + 128;
    if (biased > 255) {
        if (ovf) *ovf = true;
        if (flags_out) *flags_out = PSL_V | (sign ? PSL_N : 0u);
        return 0u;
    }
    if (biased <= 0) {
        if (und) *und = true;
        if (flags_out) *flags_out = PSL_Z;
        return 0u;
    }
    uint32_t frac = (uint32_t)(scaled & 0x7FFFFFu);
    uint32_t w0 = ((uint32_t)sign << 15) | ((uint32_t)biased << 7) | ((frac >> 16) & 0x7Fu);
    uint32_t w1 = frac & 0xFFFFu;
    if (flags_out) *flags_out = sign ? PSL_N : 0u;
    return w0 | (w1 << 16);
}

double vax_d_to_double(uint64_t d) {
    uint32_t w0 = (uint32_t)(d & 0xFFFFu);
    uint32_t w1 = (uint32_t)((d >> 16) & 0xFFFFu);
    uint32_t w2 = (uint32_t)((d >> 32) & 0xFFFFu);
    uint32_t w3 = (uint32_t)((d >> 48) & 0xFFFFu);
    int exp = (int)((w0 >> 7) & 0xFFu);
    if (exp == 0) return 0.0;
    int sign = (int)((w0 >> 15) & 1u);
    uint64_t frac = ((uint64_t)(w0 & 0x7Fu) << 48) |
                    ((uint64_t)w1 << 32) |
                    ((uint64_t)w2 << 16) |
                    (uint64_t)w3;
    /* 2^56 = 72057594037927936.0 */
    double mant = 0.5 + (double)frac / 72057594037927936.0;
    double val = ldexp(mant, exp - 128);
    return sign ? -val : val;
}

uint64_t vax_double_to_d(double v, uint32_t *flags_out, bool *ovf, bool *und) {
    if (ovf) *ovf = false;
    if (und) *und = false;
    if (v == 0.0) {
        if (flags_out) *flags_out = PSL_Z;
        return 0ull;
    }
    int sign = (v < 0.0) ? 1 : 0;
    double av = sign ? -v : v;
    int exp = 0;
    double mant = frexp(av, &exp);
    /* IEEE double has 53-bit significand; place into top 52 fraction bits of 55-bit D-float */
    uint64_t scaled = (uint64_t)floor((mant - 0.5) * 9007199254740992.0 + 0.5); /* 2^53 */
    if (scaled >= 4503599627370496ull) { /* 2^52 */
        scaled = 0;
        exp++;
    }
    int biased = exp + 128;
    if (biased > 255) {
        if (ovf) *ovf = true;
        if (flags_out) *flags_out = PSL_V | (sign ? PSL_N : 0u);
        return 0ull;
    }
    if (biased <= 0) {
        if (und) *und = true;
        if (flags_out) *flags_out = PSL_Z;
        return 0ull;
    }
    uint64_t frac = (scaled & 0x000FFFFFFFFFFFFFull) << 3; /* 55-bit fraction */
    uint64_t w0 = ((uint64_t)sign << 15) | ((uint64_t)biased << 7) | ((frac >> 48) & 0x7Fu);
    uint64_t w1 = (frac >> 32) & 0xFFFFu;
    uint64_t w2 = (frac >> 16) & 0xFFFFu;
    uint64_t w3 = frac & 0xFFFFu;
    if (flags_out) *flags_out = sign ? PSL_N : 0u;
    return w0 | (w1 << 16) | (w2 << 32) | (w3 << 48);
}

double vax_g_to_double(uint64_t g) {
    uint32_t w0 = (uint32_t)(g & 0xFFFFu);
    uint32_t w1 = (uint32_t)((g >> 16) & 0xFFFFu);
    uint32_t w2 = (uint32_t)((g >> 32) & 0xFFFFu);
    uint32_t w3 = (uint32_t)((g >> 48) & 0xFFFFu);
    int exp = (int)((w0 >> 4) & 0x7FFu);
    if (exp == 0) return 0.0;
    int sign = (int)((w0 >> 15) & 1u);
    uint64_t frac = ((uint64_t)(w0 & 0x0Fu) << 48) |
                    ((uint64_t)w1 << 32) |
                    ((uint64_t)w2 << 16) |
                    (uint64_t)w3;
    /* 2^53 = 9007199254740992.0 */
    double mant = 0.5 + (double)frac / 9007199254740992.0;
    double val = ldexp(mant, exp - 1024);
    return sign ? -val : val;
}

uint64_t vax_double_to_g(double v, uint32_t *flags_out, bool *ovf, bool *und) {
    if (ovf) *ovf = false;
    if (und) *und = false;
    if (v == 0.0) {
        if (flags_out) *flags_out = PSL_Z;
        return 0ull;
    }
    int sign = (v < 0.0) ? 1 : 0;
    double av = sign ? -v : v;
    int exp = 0;
    double mant = frexp(av, &exp);
    uint64_t scaled = (uint64_t)floor((mant - 0.5) * 9007199254740992.0 + 0.5); /* 2^53 */
    if (scaled >= 4503599627370496ull) { /* 2^52 */
        scaled = 0;
        exp++;
    }
    int biased = exp + 1024;
    if (biased > 2047) {
        if (ovf) *ovf = true;
        if (flags_out) *flags_out = PSL_V | (sign ? PSL_N : 0u);
        return 0ull;
    }
    if (biased <= 0) {
        if (und) *und = true;
        if (flags_out) *flags_out = PSL_Z;
        return 0ull;
    }
    uint64_t frac = scaled & 0x000FFFFFFFFFFFFFull;
    uint64_t w0 = ((uint64_t)sign << 15) | ((uint64_t)biased << 4) | ((frac >> 48) & 0x0Fu);
    uint64_t w1 = (frac >> 32) & 0xFFFFu;
    uint64_t w2 = (frac >> 16) & 0xFFFFu;
    uint64_t w3 = frac & 0xFFFFu;
    if (flags_out) *flags_out = sign ? PSL_N : 0u;
    return w0 | (w1 << 16) | (w2 << 32) | (w3 << 48);
}

/* =========================================================================
 * Exact arithmetic for the instructions
 * ========================================================================= */
vax_ufp_t vax_fp_unpack(vax_fp_fmt_t fmt, uint64_t raw) {
    uint32_t lo = (uint32_t)raw, hi = (fmt == VAX_FP_F) ? 0u : (uint32_t)(raw >> 32);
    lo = (lo << 16) | (lo >> 16);
    hi = (hi << 16) | (hi >> 16);
    uint64_t x = ((uint64_t)lo << 32) | hi;
    bool g = (fmt == VAX_FP_G);
    int exp = g ? (int)((lo >> 20) & 0x7FFu) : (int)((lo >> 23) & 0xFFu);
    vax_ufp_t v = { 0, 0, (lo >> 31) != 0u };
    if (exp != 0) {
        v.m = (x << (g ? 11 : 8)) | (1ull << 63);
        v.e = exp - (g ? 1024 : 128);
    }
    return v;
}

uint64_t vax_fp_pack(vax_fp_fmt_t fmt, vax_ufp_t v, uint32_t *cc, bool *ovf, bool *und) {
    *ovf = false;
    *und = false;
    *cc = PSL_Z;
    if (v.m == 0u) return 0u;

    bool g = (fmt == VAX_FP_G);
    uint64_t half = (fmt == VAX_FP_F) ? (1ull << 39) : g ? (1ull << 10) : (1ull << 7);
    uint64_t m = v.m + half;
    int32_t e = v.e + (g ? 1024 : 128);
    if (m < half) { m = 0; e++; } /* Carry out: fraction 0.1000... */
    if (e > (g ? 2047 : 255)) { *ovf = true; *cc = PSL_V | (v.neg ? PSL_N : 0u); return 0u; }
    if (e <= 0) { *und = true; return 0u; }

    m &= ~(1ull << 63) & ~(half * 2u - 1u);
    uint64_t x = (m >> (g ? 11 : 8)) | ((uint64_t)(uint32_t)e << (g ? 52 : 55)) |
                 ((uint64_t)v.neg << 63);
    uint32_t lo = (uint32_t)(x >> 32), hi = (uint32_t)x;
    *cc = v.neg ? PSL_N : 0u;
    return (uint64_t)((lo << 16) | (lo >> 16)) | ((uint64_t)((hi << 16) | (hi >> 16)) << 32);
}

static vax_ufp_t fp_norm(vax_ufp_t v) {
    if (v.m == 0u) return (vax_ufp_t){ 0, 0, false };
#if defined(__GNUC__)
    int n = __builtin_clzll(v.m);
    v.m <<= n;
    v.e -= n;
#else
    for (int n = 32; n; n >>= 1) {
        if ((v.m >> (64 - n)) == 0u) { v.m <<= n; v.e -= n; }
    }
#endif
    return v;
}

vax_ufp_t vax_fp_from_int(int32_t i) {
    uint32_t mag = (i < 0) ? 0u - (uint32_t)i : (uint32_t)i;
    return fp_norm((vax_ufp_t){ (uint64_t)mag << 32, 32, i < 0 });
}

/* Out of range: V and the low-order bits of the true result */
int32_t vax_fp_to_int(vax_ufp_t v, int bits, bool rounded, bool *ovf) {
    uint64_t mag = 0;
    if (v.m != 0u && v.e >= 0) {
        if (v.e == 0)       mag = 0;
        else if (v.e <= 64) mag = v.m >> (64 - v.e);
        else if (v.e < 128) mag = v.m << (v.e - 64);
        if (rounded && v.e < 64) mag += (v.m >> (63 - v.e)) & 1u;
    }
    uint64_t lim = (1ull << (bits - 1)) - (v.neg ? 0u : 1u);
    *ovf = (v.m != 0u && v.e > 64) || mag > lim;
    uint32_t r = v.neg ? 0u - (uint32_t)mag : (uint32_t)mag;
    return (int32_t)r;
}

int vax_fp_cmp(vax_ufp_t a, vax_ufp_t b) {
    if (a.m == 0u && b.m == 0u) return 0;
    if (a.m == 0u) return b.neg ? 1 : -1;
    if (b.m == 0u || a.neg != b.neg) return a.neg ? -1 : 1;
    int c = (a.e != b.e) ? ((a.e < b.e) ? -1 : 1) : (a.m != b.m) ? ((a.m < b.m) ? -1 : 1) : 0;
    return a.neg ? -c : c;
}

vax_ufp_t vax_fp_add(vax_ufp_t a, vax_ufp_t b) {
    if (b.m == 0u) return a;
    if (a.m == 0u) return b;
    if (a.e < b.e || (a.e == b.e && a.m < b.m)) { vax_ufp_t t = a; a = b; b = t; }
    int d = a.e - b.e;
    uint64_t s = (d < 64) ? (b.m >> d) : 0u;
    if (a.neg == b.neg) {
        uint64_t m = a.m + s;
        if (m < s) { m = (m >> 1) | (1ull << 63); a.e++; }
        a.m = m;
        return a;
    }
    bool lost = (d != 0) && (d >= 64 || (b.m << (64 - d)) != 0u);
    a.m -= s + (lost ? 1u : 0u);
    return fp_norm(a);
}

/* The fraction of the product is ANDed with mask before normalization (EMODx and POLYx) */
vax_ufp_t vax_fp_mul(vax_ufp_t a, vax_ufp_t b, uint64_t mask) {
    if (a.m == 0u || b.m == 0u) return (vax_ufp_t){ 0, 0, false };
    uint32_t ah = (uint32_t)(a.m >> 32), al = (uint32_t)a.m;
    uint32_t bh = (uint32_t)(b.m >> 32), bl = (uint32_t)b.m;
    uint64_t ll = (uint64_t)al * bl;
    uint64_t m1 = (uint64_t)ah * bl + (ll >> 32);
    uint64_t m2 = (uint64_t)al * bh + (uint32_t)m1;
    uint64_t hi = ((uint64_t)ah * bh + (m1 >> 32) + (m2 >> 32)) & mask;
    return fp_norm((vax_ufp_t){ hi, a.e + b.e, a.neg != b.neg });
}

vax_ufp_t vax_fp_div(vax_ufp_t a, vax_ufp_t b) {
    if (a.m == 0u) return (vax_ufp_t){ 0, 0, false };
    uint64_t r = a.m, q = 0;
    int n = 64;
    int32_t e = a.e - b.e;
    if (r >= b.m) { r -= b.m; q = 1; n = 63; e++; }
    while (n-- > 0) {
        bool carry = (r >> 63) != 0u;
        r <<= 1;
        q <<= 1;
        if (carry || r >= b.m) { r -= b.m; q |= 1u; }
    }
    return (vax_ufp_t){ q, e, a.neg != b.neg };
}

vax_ufp_t vax_fp_fraction(vax_ufp_t v) {
    if (v.e <= 0) return v;
    v.m = (v.e < 64) ? (v.m << v.e) : 0u;
    v.e = 0;
    return fp_norm(v);
}
