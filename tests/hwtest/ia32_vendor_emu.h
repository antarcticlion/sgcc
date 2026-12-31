// ia32_vendor_emu.h — run_pe32 用: VIA PadLock / Zhaoxin GMI / IBM SLC の命令のエミュレーション
// ホストの CPU にない命令を SIGILL / SIGSEGV で受けて計算する。命令が求める前提（番地の境界、開始時の
// EAX、作業領域の見出しなど）も調べ、破られていれば理由を出して終わる（コード生成の誤りを見逃さないため）。
// 2027-01-01 (MIT License)
#ifndef SGCC_HWTEST_IA32_VENDOR_EMU_H
#define SGCC_HWTEST_IA32_VENDOR_EMU_H

#define VE_PTR(a) ((uint8_t *)(uintptr_t)(a))

static void ve_require(bool ok, const char *insn, const char *why) {
    if (ok) return;
    fprintf(stderr, "run_pe32: %s: %s\n", insn, why);
    _exit(133);
}
static uint32_t ve_rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
static uint32_t ve_ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static uint32_t ve_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void ve_put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

// ---- AES（S-box は起動時に計算）----
static uint8_t g_aes_s[256], g_aes_i[256];
static uint8_t ve_xt(uint8_t a) { return (uint8_t)((a << 1) ^ ((a & 0x80u) ? 0x1Bu : 0u)); }
static uint8_t ve_gm(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (; b; b >>= 1, a = ve_xt(a)) if (b & 1u) r ^= a;
    return r;
}
static void ve_aes_init(void) {
    if (g_aes_s[0]) return;
    uint8_t p = 1, q = 1;
    do {
        p = (uint8_t)(p ^ ve_xt(p));                 // p *= 3
        q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4);
        if (q & 0x80u) q ^= 0x09u;                   // q /= 3
        uint8_t x = (uint8_t)(q ^ (uint8_t)((q << 1) | (q >> 7)) ^ (uint8_t)((q << 2) | (q >> 6)) ^
                              (uint8_t)((q << 3) | (q >> 5)) ^ (uint8_t)((q << 4) | (q >> 4)) ^ 0x63u);
        g_aes_s[p] = x; g_aes_i[x] = p;
    } while (p != 1);
    g_aes_s[0] = 0x63; g_aes_i[0x63] = 0;
}
typedef struct { uint8_t rk[240]; int nr; } ve_aes_t;
static void ve_aes_key(ve_aes_t *k, const uint8_t *key, int nk) {
    ve_aes_init();
    k->nr = nk + 6;
    memcpy(k->rk, key, (size_t)nk * 4u);
    uint8_t rc = 1;
    for (int i = nk; i < 4 * (k->nr + 1); i++) {
        uint8_t t[4];
        memcpy(t, k->rk + 4 * (i - 1), 4);
        if (i % nk == 0) {
            uint8_t t0 = t[0];
            t[0] = (uint8_t)(g_aes_s[t[1]] ^ rc); t[1] = g_aes_s[t[2]];
            t[2] = g_aes_s[t[3]]; t[3] = g_aes_s[t0];
            rc = ve_xt(rc);
        } else if (nk > 6 && i % nk == 4) {
            for (int j = 0; j < 4; j++) t[j] = g_aes_s[t[j]];
        }
        for (int j = 0; j < 4; j++) k->rk[4 * i + j] = (uint8_t)(k->rk[4 * (i - nk) + j] ^ t[j]);
    }
}
static void ve_aes_ark(uint8_t *s, const uint8_t *rk) { for (int i = 0; i < 16; i++) s[i] ^= rk[i]; }
static void ve_aes_block(const void *ctx, const uint8_t *in, uint8_t *out, bool dec) {
    const ve_aes_t *k = (const ve_aes_t *)ctx;
    uint8_t s[16], t[16];
    memcpy(s, in, 16);
    ve_aes_ark(s, k->rk + (dec ? 16 * k->nr : 0));
    for (int r = 1; r <= k->nr; r++) {
        if (!dec) {
            for (int c = 0; c < 4; c++)
                for (int y = 0; y < 4; y++) t[4 * c + y] = g_aes_s[s[4 * ((c + y) & 3) + y]];
        } else {
            for (int c = 0; c < 4; c++)
                for (int y = 0; y < 4; y++) t[4 * ((c + y) & 3) + y] = g_aes_i[s[4 * c + y]];
            ve_aes_ark(t, k->rk + 16 * (k->nr - r));
        }
        if (r < k->nr) {
            static const uint8_t e[4] = {2, 3, 1, 1}, d[4] = {14, 11, 13, 9};
            const uint8_t *m = dec ? d : e;
            for (int c = 0; c < 4; c++)
                for (int y = 0; y < 4; y++) {
                    uint8_t v = 0;
                    for (int j = 0; j < 4; j++) v ^= ve_gm(t[4 * c + j], m[(j - y) & 3]);
                    s[4 * c + y] = v;
                }
        } else memcpy(s, t, 16);
        if (!dec) ve_aes_ark(s, k->rk + 16 * r);
    }
    memcpy(out, s, 16);
}

// ---- SM4（GB/T 32907）----
static const uint8_t k_sm4_s[256] = {
    0xD6, 0x90, 0xE9, 0xFE, 0xCC, 0xE1, 0x3D, 0xB7, 0x16, 0xB6, 0x14, 0xC2,
    0x28, 0xFB, 0x2C, 0x05, 0x2B, 0x67, 0x9A, 0x76, 0x2A, 0xBE, 0x04, 0xC3,
    0xAA, 0x44, 0x13, 0x26, 0x49, 0x86, 0x06, 0x99, 0x9C, 0x42, 0x50, 0xF4,
    0x91, 0xEF, 0x98, 0x7A, 0x33, 0x54, 0x0B, 0x43, 0xED, 0xCF, 0xAC, 0x62,
    0xE4, 0xB3, 0x1C, 0xA9, 0xC9, 0x08, 0xE8, 0x95, 0x80, 0xDF, 0x94, 0xFA,
    0x75, 0x8F, 0x3F, 0xA6, 0x47, 0x07, 0xA7, 0xFC, 0xF3, 0x73, 0x17, 0xBA,
    0x83, 0x59, 0x3C, 0x19, 0xE6, 0x85, 0x4F, 0xA8, 0x68, 0x6B, 0x81, 0xB2,
    0x71, 0x64, 0xDA, 0x8B, 0xF8, 0xEB, 0x0F, 0x4B, 0x70, 0x56, 0x9D, 0x35,
    0x1E, 0x24, 0x0E, 0x5E, 0x63, 0x58, 0xD1, 0xA2, 0x25, 0x22, 0x7C, 0x3B,
    0x01, 0x21, 0x78, 0x87, 0xD4, 0x00, 0x46, 0x57, 0x9F, 0xD3, 0x27, 0x52,
    0x4C, 0x36, 0x02, 0xE7, 0xA0, 0xC4, 0xC8, 0x9E, 0xEA, 0xBF, 0x8A, 0xD2,
    0x40, 0xC7, 0x38, 0xB5, 0xA3, 0xF7, 0xF2, 0xCE, 0xF9, 0x61, 0x15, 0xA1,
    0xE0, 0xAE, 0x5D, 0xA4, 0x9B, 0x34, 0x1A, 0x55, 0xAD, 0x93, 0x32, 0x30,
    0xF5, 0x8C, 0xB1, 0xE3, 0x1D, 0xF6, 0xE2, 0x2E, 0x82, 0x66, 0xCA, 0x60,
    0xC0, 0x29, 0x23, 0xAB, 0x0D, 0x53, 0x4E, 0x6F, 0xD5, 0xDB, 0x37, 0x45,
    0xDE, 0xFD, 0x8E, 0x2F, 0x03, 0xFF, 0x6A, 0x72, 0x6D, 0x6C, 0x5B, 0x51,
    0x8D, 0x1B, 0xAF, 0x92, 0xBB, 0xDD, 0xBC, 0x7F, 0x11, 0xD9, 0x5C, 0x41,
    0x1F, 0x10, 0x5A, 0xD8, 0x0A, 0xC1, 0x31, 0x88, 0xA5, 0xCD, 0x7B, 0xBD,
    0x2D, 0x74, 0xD0, 0x12, 0xB8, 0xE5, 0xB4, 0xB0, 0x89, 0x69, 0x97, 0x4A,
    0x0C, 0x96, 0x77, 0x7E, 0x65, 0xB9, 0xF1, 0x09, 0xC5, 0x6E, 0xC6, 0x84,
    0x18, 0xF0, 0x7D, 0xEC, 0x3A, 0xDC, 0x4D, 0x20, 0x79, 0xEE, 0x5F, 0x3E,
    0xD7, 0xCB, 0x39, 0x48,
};
static uint32_t ve_sm4_tau(uint32_t a) {
    return ((uint32_t)k_sm4_s[a >> 24] << 24) | ((uint32_t)k_sm4_s[(a >> 16) & 255u] << 16) |
           ((uint32_t)k_sm4_s[(a >> 8) & 255u] << 8) | k_sm4_s[a & 255u];
}
static void ve_sm4_key(uint32_t rk[32], const uint8_t *key) {
    static const uint32_t fk[4] = {0xA3B1BAC6u, 0x56AA3350u, 0x677D9197u, 0xB27022DCu};
    uint32_t k[36];
    for (int i = 0; i < 4; i++) k[i] = ve_be32(key + 4 * i) ^ fk[i];
    for (int i = 0; i < 32; i++) {
        uint32_t ck = 0;
        for (int j = 0; j < 4; j++) ck = (ck << 8) | (uint32_t)(((4 * i + j) * 7) & 255);
        uint32_t b = ve_sm4_tau(k[i + 1] ^ k[i + 2] ^ k[i + 3] ^ ck);
        k[i + 4] = k[i] ^ b ^ ve_rol(b, 13) ^ ve_rol(b, 23);
        rk[i] = k[i + 4];
    }
}
static void ve_sm4_block(const void *ctx, const uint8_t *in, uint8_t *out, bool dec) {
    const uint32_t *rk = (const uint32_t *)ctx;
    uint32_t x[36];
    for (int i = 0; i < 4; i++) x[i] = ve_be32(in + 4 * i);
    for (int i = 0; i < 32; i++) {
        uint32_t b = ve_sm4_tau(x[i + 1] ^ x[i + 2] ^ x[i + 3] ^ rk[dec ? 31 - i : i]);
        x[i + 4] = x[i] ^ b ^ ve_rol(b, 2) ^ ve_rol(b, 10) ^ ve_rol(b, 18) ^ ve_rol(b, 24);
    }
    for (int i = 0; i < 4; i++) ve_put_be32(out + 4 * i, x[35 - i]);
}

// ---- 16 バイトブロック暗号のモード ----
typedef enum { VE_ECB, VE_CBC, VE_CTR, VE_CFB, VE_OFB } ve_mode_t;
typedef void (*ve_block_t)(const void *ctx, const uint8_t *in, uint8_t *out, bool dec);
static void ve_crypt(ve_block_t f, const void *ctx, ve_mode_t mode, bool dec, uint8_t *dst,
                     const uint8_t *src, const uint8_t *iv0, uint32_t blocks) {
    uint8_t iv[16] = {0}, in[16], ks[16];
    if (mode != VE_ECB) memcpy(iv, iv0, 16);
    for (; blocks; blocks--, src += 16, dst += 16) {
        memcpy(in, src, 16);
        if (mode == VE_ECB) { f(ctx, in, dst, dec); continue; }
        if (mode == VE_CBC) {
            if (!dec) for (int i = 0; i < 16; i++) in[i] ^= iv[i];
            f(ctx, in, ks, dec);
            if (dec) for (int i = 0; i < 16; i++) ks[i] ^= iv[i];
            memcpy(iv, dec ? in : ks, 16);
            memcpy(dst, ks, 16);
            continue;
        }
        f(ctx, iv, ks, false);
        for (int i = 0; i < 16; i++) dst[i] = (uint8_t)(in[i] ^ ks[i]);
        if (mode == VE_OFB) memcpy(iv, ks, 16);
        else if (mode == VE_CFB) memcpy(iv, dec ? in : dst, 16);
        else for (int i = 15; i >= 0 && ++iv[i] == 0; i--) { }
    }
}

// ---- SHA-1 / SHA-256 / SM3 の圧縮関数 ----
static void ve_sha1_block(uint32_t *h, const uint8_t *p) {
    uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        w[i] = i < 16 ? ve_be32(p + 4 * i) : ve_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t f = i < 20 ? ((b & c) | (~b & d)) + 0x5A827999u : i < 40 ? (b ^ c ^ d) + 0x6ED9EBA1u :
                     i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDCu : (b ^ c ^ d) + 0xCA62C1D6u;
        uint32_t t = ve_rol(a, 5) + f + e + w[i];
        e = d; d = c; c = ve_rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}
static const uint32_t k_sha256[64] = {
    0x428A2F98u, 0x71374491u, 0xB5C0FBCFu, 0xE9B5DBA5u, 0x3956C25Bu, 0x59F111F1u,
    0x923F82A4u, 0xAB1C5ED5u, 0xD807AA98u, 0x12835B01u, 0x243185BEu, 0x550C7DC3u,
    0x72BE5D74u, 0x80DEB1FEu, 0x9BDC06A7u, 0xC19BF174u, 0xE49B69C1u, 0xEFBE4786u,
    0x0FC19DC6u, 0x240CA1CCu, 0x2DE92C6Fu, 0x4A7484AAu, 0x5CB0A9DCu, 0x76F988DAu,
    0x983E5152u, 0xA831C66Du, 0xB00327C8u, 0xBF597FC7u, 0xC6E00BF3u, 0xD5A79147u,
    0x06CA6351u, 0x14292967u, 0x27B70A85u, 0x2E1B2138u, 0x4D2C6DFCu, 0x53380D13u,
    0x650A7354u, 0x766A0ABBu, 0x81C2C92Eu, 0x92722C85u, 0xA2BFE8A1u, 0xA81A664Bu,
    0xC24B8B70u, 0xC76C51A3u, 0xD192E819u, 0xD6990624u, 0xF40E3585u, 0x106AA070u,
    0x19A4C116u, 0x1E376C08u, 0x2748774Cu, 0x34B0BCB5u, 0x391C0CB3u, 0x4ED8AA4Au,
    0x5B9CCA4Fu, 0x682E6FF3u, 0x748F82EEu, 0x78A5636Fu, 0x84C87814u, 0x8CC70208u,
    0x90BEFFFAu, 0xA4506CEBu, 0xBEF9A3F7u, 0xC67178F2u,
};
static void ve_sha256_block(uint32_t *h, const uint8_t *p) {
    uint32_t w[64], s[8];
    memcpy(s, h, 32);
    for (int i = 0; i < 64; i++) {
        w[i] = i < 16 ? ve_be32(p + 4 * i) :
               w[i - 16] + (ve_ror(w[i - 15], 7) ^ ve_ror(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] +
               (ve_ror(w[i - 2], 17) ^ ve_ror(w[i - 2], 19) ^ (w[i - 2] >> 10));
        uint32_t t1 = s[7] + (ve_ror(s[4], 6) ^ ve_ror(s[4], 11) ^ ve_ror(s[4], 25)) +
                      ((s[4] & s[5]) ^ (~s[4] & s[6])) + k_sha256[i] + w[i];
        uint32_t t2 = (ve_ror(s[0], 2) ^ ve_ror(s[0], 13) ^ ve_ror(s[0], 22)) +
                      ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
        memmove(s + 1, s, 28);
        s[4] += t1; s[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += s[i];
}
static uint32_t ve_sm3_p1(uint32_t x) { return x ^ ve_rol(x, 15) ^ ve_rol(x, 23); }
static void ve_sm3_block(uint32_t *st, const uint8_t *p) {
    uint32_t h[8], v[8], w[68];
    for (int i = 0; i < 8; i++) v[i] = h[i] = ve_be32((const uint8_t *)(st + i)); // 状態はビッグエンディアン
    for (int i = 0; i < 68; i++)
        w[i] = i < 16 ? ve_be32(p + 4 * i) :
               ve_sm3_p1(w[i - 16] ^ w[i - 9] ^ ve_rol(w[i - 3], 15)) ^ ve_rol(w[i - 13], 7) ^ w[i - 6];
    for (int j = 0; j < 64; j++) {
        uint32_t t = j < 16 ? 0x79CC4519u : 0x7A879D8Au;
        if (j & 31) t = ve_rol(t, j & 31);
        uint32_t s1 = ve_rol(ve_rol(v[0], 12) + v[4] + t, 7), s2 = s1 ^ ve_rol(v[0], 12);
        uint32_t ff = j < 16 ? v[0] ^ v[1] ^ v[2] : (v[0] & v[1]) | (v[0] & v[2]) | (v[1] & v[2]);
        uint32_t gg = j < 16 ? v[4] ^ v[5] ^ v[6] : (v[4] & v[5]) | (~v[4] & v[6]);
        uint32_t t1 = ff + v[3] + s2 + (w[j] ^ w[j + 4]), t2 = gg + v[7] + s1 + w[j];
        v[3] = v[2]; v[2] = ve_rol(v[1], 9); v[1] = v[0]; v[0] = t1;
        v[7] = v[6]; v[6] = ve_rol(v[5], 19); v[5] = v[4]; v[4] = t2 ^ ve_rol(t2, 9) ^ ve_rol(t2, 17);
    }
    for (int i = 0; i < 8; i++) ve_put_be32((uint8_t *)(st + i), h[i] ^ v[i]);
}
// EAX=0: len バイトのハッシュを最後まで計算 / EAX=-1: len 個の 64 バイトブロックだけ
static void ve_hash(void (*f)(uint32_t *, const uint8_t *), uint32_t *st, const uint8_t *src,
                    uint32_t len, bool blocks_only) {
    if (blocks_only) { for (; len; len--, src += 64) f(st, src); return; }
    uint32_t left = len;
    for (; left >= 64; left -= 64, src += 64) f(st, src);
    uint8_t b[128] = {0};
    memcpy(b, src, left);
    b[left] = 0x80;
    uint32_t n = left < 56 ? 64 : 128;
    ve_put_be32(b + n - 8, len >> 29);
    ve_put_be32(b + n - 4, len << 3);
    f(st, b);
    if (n == 128) f(st, b + 64);
}

// ---- 多倍長（32 ビット語、下位から）: r = a*b mod m ----
#define VE_BN_MAX 1024 // 32768 ビット
static int ve_bn_cmp(const uint32_t *a, const uint32_t *b, int n) {
    for (int i = n - 1; i >= 0; i--) if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1;
    return 0;
}
static void ve_bn_dbladd(uint32_t *r, const uint32_t *a, const uint32_t *m, int n, bool dbl) {
    uint64_t c = 0;
    for (int i = 0; i < n; i++) { c += (uint64_t)r[i] + (dbl ? r[i] : a[i]); r[i] = (uint32_t)c; c >>= 32; }
    if (c || ve_bn_cmp(r, m, n) >= 0) {
        int64_t d = 0;
        for (int i = 0; i < n; i++) { d += (int64_t)r[i] - m[i]; r[i] = (uint32_t)d; d >>= 32; }
    }
}
static void ve_bn_modmul(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *m, int n) {
    static uint32_t t[VE_BN_MAX];
    memset(t, 0, (size_t)n * 4u);
    for (int i = n * 32 - 1; i >= 0; i--) {
        ve_bn_dbladd(t, NULL, m, n, true);
        if ((b[i / 32] >> (i & 31)) & 1u) ve_bn_dbladd(t, a, m, n, false);
    }
    memcpy(r, t, (size_t)n * 4u);
}
static bool ve_bits_ok(uint32_t bits) { return bits >= 256 && bits <= 32768 && bits % 128 == 0; }

// ---- 命令の解釈。処理したら true ----
static bool ve_padlock(ucontext_t *uc, const uint8_t *code) {
    greg_t *g = uc->uc_mcontext.gregs;
    uint32_t eax = (uint32_t)g[REG_EAX], ebx = (uint32_t)g[REG_EBX], ecx = (uint32_t)g[REG_ECX];
    uint32_t edx = (uint32_t)g[REG_EDX], esi = (uint32_t)g[REG_ESI], edi = (uint32_t)g[REG_EDI];

    if (code[0] == 0x0F && code[1] == 0x3F) { // JMPAI EAX（代替命令は模擬せず、飛び先へ移るだけ）
        g[REG_EIP] = (greg_t)eax;
        return true;
    }
    if (code[0] == 0x0F && code[1] == 0xA7 && code[2] == 0xC0) { // XSTORE
        uint32_t cnt = 8u >> (edx & 3u);
        for (uint32_t i = 0; i < 8; i++) VE_PTR(edi)[i] = (uint8_t)(0xA5u ^ (i * 0x1Du));
        g[REG_EAX] = (greg_t)(0x40u | cnt); // bit 6 = RNG 有効
        g[REG_EDI] = (greg_t)(edi + cnt);
        g[REG_EIP] += 3;
        return true;
    }
    if (code[0] == 0xF2 && code[1] == 0x0F && code[2] == 0xA6 && code[3] == 0xC0) {
        // SM2: 計算はせず、レジスタの受け渡しだけを確かめる
        g[REG_EAX] = (greg_t)(eax ^ ebx); g[REG_ECX] = (greg_t)(ecx + esi); g[REG_EDI] = (greg_t)~edi;
        g[REG_EDX] = (greg_t)((edx & 0x3Fu) == 0x04u ? edx : (edx | 0x40u));
        g[REG_EIP] += 4;
        return true;
    }
    if (code[0] != 0xF3 || code[1] != 0x0F || (code[2] != 0xA6 && code[2] != 0xA7)) return false;
    uint8_t sub = code[3];
    if (code[2] == 0xA7 && sub >= 0xC8 && sub <= 0xE8 && (sub & 7u) == 0) { // XCRYPT*
        static ve_aes_t k;
        static uint32_t cw;
        static bool loaded = false;
        // 実機は EFLAGS bit 30 が立っている間、前回の鍵と制御語を使い続ける。POPFD で落ちる
        if (!loaded || code[-1] == 0x9D) {
            ve_require((edx & 15u) == 0, "xcrypt", "control word is not 16-byte aligned");
            cw = rd32(VE_PTR(edx));
            int nk = 4 + 2 * (int)((cw >> 10) & 3u);
            ve_require((cw & 15u) == (uint32_t)(nk + 6), "xcrypt", "round count does not match key size");
            ve_aes_key(&k, VE_PTR(ebx), nk);
            loaded = true;
        }
        ve_mode_t mode = (ve_mode_t)((sub - 0xC8u) >> 3);
        ve_crypt(ve_aes_block, &k, mode, (cw & 0x200u) != 0, VE_PTR(edi), VE_PTR(esi), VE_PTR(eax), ecx);
    } else if (code[2] == 0xA7 && sub == 0xF0) { // CCS_ENCRYPT (SM4)
        uint32_t m = (eax >> 6) & 31u, rk[32];
        ve_require((eax & 0x3Eu) == 0x20u && (eax >> 11) == 0 && m && !(m & (m - 1u)), "ccs_encrypt",
                   "invalid control word");
        ve_mode_t mode = m == 1 ? VE_ECB : m == 2 ? VE_CBC : m == 4 ? VE_CFB : m == 8 ? VE_OFB : VE_CTR;
        ve_sm4_key(rk, VE_PTR(ebx));
        ve_crypt(ve_sm4_block, rk, mode, (eax & 1u) != 0, VE_PTR(edi), VE_PTR(esi), VE_PTR(edx), ecx);
    } else if (code[2] == 0xA6 && (sub == 0xC8 || sub == 0xD0 || sub == 0xE8)) { // XSHA1/XSHA256/CCS_HASH
        ve_require(eax == 0 || eax == 0xFFFFFFFFu, "hash", "EAX must be 0 or -1");
        ve_require((edi & 15u) == 0, "hash", "state is not 16-byte aligned");
        if (sub == 0xE8) ve_require(ebx == 0x20u, "ccs_hash", "EBX must be 20h (SM3)");
        ve_hash(sub == 0xC8 ? ve_sha1_block : sub == 0xD0 ? ve_sha256_block : ve_sm3_block,
                (uint32_t *)(uintptr_t)edi, VE_PTR(esi), ecx, eax != 0);
    } else if (code[2] == 0xA6 && sub == 0xC0) { // MONTMUL: r = a*b*2^-bits mod m
        const uint32_t *p = (const uint32_t *)(uintptr_t)esi;
        ve_require(ve_bits_ok(ecx) && eax == 0, "montmul", "bad bit count or EAX != 0");
        int n = (int)(ecx / 32u);
        for (int i = 1; i <= 5; i++) ve_require((p[i] & 15u) == 0, "montmul", "buffer is not 16-byte aligned");
        uint32_t *r = (uint32_t *)(uintptr_t)p[3];
        const uint32_t *m = (const uint32_t *)(uintptr_t)p[4];
        ve_require(p[0] * m[0] == 0xFFFFFFFFu, "montmul", "bad negated modular inverse");
        for (int i = 0; i < n; i++) ve_require(r[i] == 0, "montmul", "result buffer is not zeroed");
        ve_bn_modmul(r, (const uint32_t *)(uintptr_t)p[1], (const uint32_t *)(uintptr_t)p[2], m, n);
        for (uint32_t k = 0; k < ecx; k++) { // 1 ビットずつ 2 で割る
            uint64_t c = 0;
            bool odd = (r[0] & 1u) != 0;
            for (int i = 0; i < n; i++) { c += (uint64_t)r[i] + (odd ? m[i] : 0u); r[i] = (uint32_t)c; c >>= 32; }
            for (int i = 0; i < n; i++) r[i] = (r[i] >> 1) | ((i + 1 < n ? r[i + 1] : (uint32_t)c) << 31);
        }
    } else if (code[2] == 0xA6 && (sub == 0xF0 || sub == 0xF8)) { // MONTMUL2 / XMODEXP
        const uint32_t *a = (const uint32_t *)(uintptr_t)eax, *b = (const uint32_t *)(uintptr_t)ebx;
        const uint32_t *m = (const uint32_t *)(uintptr_t)edx, *s = (const uint32_t *)(uintptr_t)esi;
        ve_require(ve_bits_ok(ecx), "montmul2/xmodexp", "bad bit count");
        int n = (int)(ecx / 32u);
        ve_require(s[0] == 0 && s[1] == 0 && s[2] == ecx && s[3] == 0, "montmul2/xmodexp", "bad scratchpad header");
        ve_require((m[0] & 1u) && ve_bn_cmp(a, m, n) < 0 && ve_bn_cmp(b, m, n) < 0, "montmul2/xmodexp",
                   "modulus must be odd and greater than both inputs");
        static uint32_t r[VE_BN_MAX];
        if (sub == 0xF0) ve_bn_modmul(r, a, b, m, n);
        else {
            memset(r, 0, sizeof r);
            r[0] = 1;
            for (int i = n * 32 - 1; i >= 0; i--) {
                ve_bn_modmul(r, r, r, m, n);
                if ((b[i / 32] >> (i & 31)) & 1u) ve_bn_modmul(r, r, a, m, n);
            }
        }
        memcpy(VE_PTR(edi), r, (size_t)n * 4u);
    } else {
        return false;
    }
    g[REG_ECX] = 0;
    g[REG_EIP] += 4;
    return true;
}

// 利用者モードでは特権違反（SIGSEGV）になる命令: RDMSR / WRMSR / INVD / WBINVD
static bool ve_privileged(ucontext_t *uc, const uint8_t *code) {
    static struct { uint32_t msr, lo, hi; } m[] = {{0x1000, 0, 0}, {0x1001, 0, 0}, {0x1002, 0, 0}, {0x1004, 0, 0}};
    greg_t *g = uc->uc_mcontext.gregs;
    if (code[0] != 0x0F) return false;
    if (code[1] == 0x30 || code[1] == 0x32) {
        size_t i = 0;
        while (i < sizeof m / sizeof m[0] && m[i].msr != (uint32_t)g[REG_ECX]) i++;
        ve_require(i < sizeof m / sizeof m[0], "rdmsr/wrmsr", "not an IBM SLC MSR");
        if (code[1] == 0x30) { m[i].lo = (uint32_t)g[REG_EAX]; m[i].hi = (uint32_t)g[REG_EDX]; }
        else                 { g[REG_EAX] = (greg_t)m[i].lo; g[REG_EDX] = (greg_t)m[i].hi; }
    } else if (code[1] != 0x08 && code[1] != 0x09) return false;
    g[REG_EIP] += 2;
    return true;
}

#endif
