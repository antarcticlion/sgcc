// s370osrun.c — S/370 の命令（sgcc が使うものだけ）と OS/360 のサービスの小さな模擬 (MIT License)
// Object Deck を読み込んで走らせる。test_sgcc_s370_os.py が使う。
//
// 使い方: s370osrun [オプション] x.obj
//   -parm 文字列      OS の PARM           -cms 語 …（-- まで）  CMS の語の並びで引数を渡す
//   -sysin ファイル   SYSIN（無ければ開けない）  -v              SYSIN を可変長（RECFM=V）にする
//   -nodd 名前        その DD を開けなくする  -at 16進 / -region 16進  読み込む番地と、取れる領域の上限
// SYSPRINT は標準出力、SYSTERM は標準エラーに、行末の空白を落として書く。終了コードはプログラムのもの。
//
// OS の決まりを破ると「fault: …」を出して 200 で終わるよう、わざと厳しくしてある:
// OS を呼ぶたびに R0・R1・R14・R15 と CC を壊す、R13 がプログラムの中のセーブエリアでなければ止める、
// EODAD へは R14 を壊して移る、開いていない DCB への GET・PUT、終わりのあとの GET、戻していない
// レジスタ・閉じていない DCB・返していない領域を見つける。
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM 0x200000u
#define A24 0xFFFFFFu
#define OSBASE 0xFF0000u // ここから上は OS の側の入口
enum { DCB_EXIT = OSBASE, GET = OSBASE + 0x100, PUT = OSBASE + 0x200, RETURN = OSBASE + 0x300 };
#define JUNK 0xDEADBEEFu
#define SA 0x10000u    // 呼び出し側のセーブエリア
#define AREA 0x80000u  // GETMAIN が渡す領域
#define RECORD 0x70000u

static uint8_t m[MEM + 512];
static uint32_t r[16], r0[16], at, size, area_len, region = 0x100000u, region0;
static int cc, is_v, ended;
static FILE *sysin;
static const char *nodd[4];
static int n_nodd;
static uint64_t steps;
static struct { uint32_t dcb; int open; } files[3]; // SYSPRINT、SYSTERM、SYSIN
static const char *const k_dd[3] = {"SYSPRINT", "SYSTERM ", "SYSIN   "};

static const char k_ascii[] = " .<(+|&!$*);~-/,%_>?`:#@'=\"[]^{}\\";
static const uint8_t k_ebcdic[] = {0x40, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F, 0x50, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0xA1, 0x60, 0x61, 0x6B, 0x6C,
                                   0x6D, 0x6E, 0x6F, 0x79, 0x7A, 0x7B, 0x7C, 0x7D, 0x7E, 0x7F, 0xAD, 0xBD, 0xB0, 0xC0, 0xD0, 0xE0};
static int to_ascii(uint8_t e) {
    static const char *const row = "ABCDEFGHI.......JKLMNOPQR........STUVWXYZ";
    if (e >= 0xF0 && e <= 0xF9) return '0' + e - 0xF0;
    const uint8_t u = e | 0x40;
    for (unsigned i = 0; i < sizeof k_ebcdic; i++)
        if (k_ebcdic[i] == e) return k_ascii[i];
    if (e >= 0x81 && u >= 0xC1 && u <= 0xE9 && row[u - 0xC1] != '.') return row[u - 0xC1] + ((e & 0x40) ? 0 : 32);
    return '?';
}
static uint8_t to_ebcdic(int c) {
    for (int e = 0; e < 256; e++)
        if (c != '?' && to_ascii((uint8_t)e) == c) return (uint8_t)e;
    return 0x6F;
}

static void fault(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fflush(stdout);
    printf("\nfault: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    exit(200);
}

static uint32_t ga(uint32_t a) { return (a & A24) < MEM ? a & A24 : (fault("address %08X", (unsigned)a), 0u); }
static uint32_t g32(uint32_t a) { a = ga(a); return (uint32_t)m[a] << 24 | (uint32_t)m[a + 1] << 16 | (uint32_t)m[a + 2] << 8 | m[a + 3]; }
static uint32_t g16(uint32_t a) { a = ga(a); return (uint32_t)m[a] << 8 | m[a + 1]; }
static void p16(uint32_t a, uint32_t v) { a = ga(a); m[a] = (uint8_t)(v >> 8); m[a + 1] = (uint8_t)v; }
static void p32(uint32_t a, uint32_t v) { p16(a, v >> 16); p16(a + 2, v); }

// ---- OS ----
static void check_sa(const char *what) {
    const uint32_t sa = r[13] & A24;
    if ((sa & 3) || sa < at || sa + 72 > at + size) fault("%s: R13 = %08X is not a save area", what, (unsigned)r[13]);
    for (int i = 0; i < 15; i++) p32(sa + 12 + 4u * (uint32_t)i, r[(i + 14) & 15]); // 呼ばれた側は 12(13) から自由に書く
}
static void clobber(uint32_t a0, uint32_t a1, uint32_t a15) { r[0] = a0; r[1] = a1; r[14] = JUNK; r[15] = a15; cc = 3; }

static int dd_of(uint32_t d) {
    char nm[9] = "";
    for (uint32_t i = 0; i < 8; i++) nm[i] = (char)to_ascii(m[ga(d + 40) + i]);
    for (int k = 0; k < 3; k++)
        if (strcmp(nm, k_dd[k]) == 0) return k;
    fault("DCB %06X: DD name '%s'", (unsigned)d, nm);
    return 0;
}

static uint32_t run(uint32_t pc);

static void os_open(uint32_t d, unsigned opt) {
    const int k = dd_of(d);
    if (files[k].open || opt != (k == 2 ? 0x80u : 0x8Fu)) fault("OPEN %s, option %02X", k_dd[k], opt);
    if (area_len == 0 || area_len > region0 - 24576) fault("OPEN: no room for buffers");
    int ok = k != 2 || sysin != NULL;
    for (int i = 0; i < n_nodd; i++)
        if (strncmp(nodd[i], k_dd[k], strlen(nodd[i])) == 0) ok = 0;
    if (!ok) { clobber(JUNK, JUNK, JUNK); return; }
    if (k == 2) {
        if (g16(d + 50) != 0x4800 || m[d + 36]) fault("SYSIN: DCB");
        if (is_v) { m[d + 36] = 0x50; p16(d + 82, 128); p16(d + 62, 1024); } // DD の側で決まっているもの
        const uint32_t ex = g32(d + 36) & A24;
        if (m[ga(ex)] != 0x85) fault("SYSIN: no DCB exit");
        uint32_t keep[16];
        memcpy(keep, r, sizeof r);
        r[1] = d; r[14] = DCB_EXIT; r[15] = g32(ex) & A24;
        if (run(r[15]) != DCB_EXIT) fault("the DCB exit did not return");
        if (memcmp(keep + 2, r + 2, 12 * 4) != 0) fault("the DCB exit changed registers");
        if (!is_v && (m[d + 36] != 0x80 || g16(d + 82) != 80 || g16(d + 62) != 80)) fault("SYSIN: RECFM, LRECL, BLKSIZE");
        if (is_v && (m[d + 36] != 0x50 || g16(d + 82) != 128 || g16(d + 62) != 1024)) fault("the DCB exit changed a known field");
    } else if (m[d + 36] != 0x80 || m[d + 51] != 0x50 || g16(d + 62) != 132 || g16(d + 82) != 132) {
        fault("%s: DCB", k_dd[k]);
    }
    p32(d + 48, 0x10000000u | (k == 2 ? (uint32_t)GET : (uint32_t)PUT));
    files[k].open = 1;
    files[k].dcb = d;
    clobber(JUNK, JUNK, JUNK);
}

static void svc(unsigned n) {
    char what[16];
    snprintf(what, sizeof what, "SVC %u", n);
    check_sa(what);
    const uint32_t l = r[1] & A24;
    if (n == 4) { // GETMAIN VC
        const uint32_t mm = g32(l) & A24, ans = g32(l + 4) & A24;
        if (g16(l + 8) != 0xE000 || area_len) fault("GETMAIN");
        uint32_t k = g32(mm + 4) < region ? g32(mm + 4) : region;
        k &= ~7u;
        if (k < g32(mm)) { clobber(JUNK, JUNK, 4); return; }
        area_len = region0 = k;
        p32(ans, AREA);
        p32(ans + 4, k);
        clobber(JUNK, JUNK, 0);
    } else if (n == 10) { // FREEMAIN R（領域の終わりか全部）
        if (r[0] == 0 || (r[1] & 7) || r[1] < AREA || r[0] > area_len || r[1] + r[0] != AREA + area_len)
            fault("FREEMAIN %08X, %08X", (unsigned)r[1], (unsigned)r[0]);
        area_len -= r[0];
        memset(m + r[1], 0xA5, r[0]);
        clobber(JUNK, JUNK, JUNK);
    } else if (n == 19) {
        os_open(g32(l) & A24, g32(l) >> 24);
    } else if (n == 20) {
        const uint32_t d = g32(l) & A24;
        const int k = dd_of(d);
        if (!files[k].open || files[k].dcb != d || !(m[l] & 0x80)) fault("CLOSE %s", k_dd[k]);
        files[k].open = 0;
        m[d + 48] &= 0xEF;
        clobber(JUNK, JUNK, JUNK);
    } else {
        fault("SVC %u", n);
    }
}

// GET と PUT。次に走る番地を返す
static uint32_t service(uint32_t pc) {
    check_sa("GET/PUT");
    const uint32_t d = r[1] & A24, back = r[14] & A24;
    const int k = dd_of(d);
    if (!files[k].open || (k == 2) != (pc == GET)) fault("GET/PUT: %s", k_dd[k]);
    if (pc == PUT) {
        const uint32_t a = ga(r[0]);
        FILE *const f = k ? stderr : stdout;
        int n = 132;
        while (n > 0 && m[a + (uint32_t)n - 1] == 0x40) n--;
        for (int i = 0; i < n; i++) fputc(to_ascii(m[a + (uint32_t)i]), f);
        fputc('\n', f);
        fflush(f);
        clobber(JUNK, JUNK, JUNK);
        return back;
    }
    char line[256];
    if (!fgets(line, sizeof line, sysin)) {
        if (ended++) fault("GET after the end of data");
        clobber(JUNK, JUNK, JUNK);
        return g32(d + 32) & A24;
    }
    line[strcspn(line, "\n")] = 0;
    uint32_t n = (uint32_t)strlen(line), p = RECORD;
    if (is_v) { p16(p, n + 4); p16(p + 2, 0); p += 4; }
    for (uint32_t i = 0; i < n; i++) m[p + i] = to_ebcdic((unsigned char)line[i]);
    for (; n < (is_v ? 0u : 80u); n++) m[p + n] = 0x40;
    memset(m + p + n, 0xC1, 8);
    clobber(JUNK, 0xFF000000u | RECORD, JUNK); // 上位バイトは当てにできない
    return back;
}

// ---- 命令 ----
static void setcc(int64_t v) { cc = v == 0 ? 0 : v < 0 ? 1 : 2; }
static void mvc(uint32_t d, uint32_t s, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) m[ga(d + i)] = m[ga(s + i)];
}
static uint32_t bd(uint32_t w) { return (w & 0xFFF) + ((w >> 12) ? r[w >> 12] : 0); }

// OS の側の番地へ移るまで走らせ、その番地を返す
static uint32_t run(uint32_t pc) {
    while (pc < OSBASE) {
        if (++steps > 400000000u) fault("too many instructions");
        if ((pc & 1) || pc + 6 > MEM) fault("branch to %06X", (unsigned)pc);
        const uint32_t here = pc;
        const unsigned op = m[pc], b1 = m[pc + 1], x = b1 >> 4, y = b1 & 15;
        if (op < 0x40) { // RR
            pc += 2;
            const uint32_t a = r[x], b = r[y];
            const int32_t sa = (int32_t)a, sb = (int32_t)b;
            int64_t v;
            switch (op) {
            case 0x05: r[x] = pc; if (y) pc = b & A24; break; // BALR（上位バイトは 0 のまま）
            case 0x06: if (y) fault("BCTR"); r[x]--; break;
            case 0x07: if (y && (x & (8u >> cc))) pc = b & A24; break;
            case 0x0A: svc(b1); break;
            case 0x12: r[x] = b; setcc(sb); break;
            case 0x13: r[x] = 0u - b; setcc(-(int64_t)sb); break;
            case 0x14: r[x] = a & b; cc = r[x] != 0; break;
            case 0x16: r[x] = a | b; cc = r[x] != 0; break;
            case 0x17: r[x] = a ^ b; cc = r[x] != 0; break;
            case 0x15: cc = a == b ? 0 : a < b ? 1 : 2; break;
            case 0x18: r[x] = b; break;
            case 0x19: cc = sa == sb ? 0 : sa < sb ? 1 : 2; break;
            case 0x1A: case 0x1B:
                v = op == 0x1A ? (int64_t)sa + sb : (int64_t)sa - sb;
                r[x] = (uint32_t)v;
                setcc(v);
                if (v != (int32_t)v) cc = 3;
                break;
            case 0x1E: case 0x1F: {
                const uint64_t u = (uint64_t)a + (op == 0x1E ? b : (uint64_t)(uint32_t)~b + 1u);
                r[x] = (uint32_t)u;
                cc = (r[x] != 0) | ((u >> 32) ? 2 : 0);
                break;
            }
            case 0x1C: case 0x1D:
                if (x & 1) fault("odd register pair at %06X", (unsigned)(here - at));
                if (op == 0x1C) v = (int64_t)(int32_t)r[x + 1] * sb;
                else {
                    const int64_t n = (int64_t)((uint64_t)a << 32 | r[x + 1]);
                    if (sb == 0 || n / sb != (int32_t)(n / sb)) fault("fixed-point divide exception at %06X", (unsigned)(here - at));
                    v = (int64_t)((uint64_t)(uint32_t)(n % sb) << 32 | (uint32_t)(n / sb));
                }
                r[x] = (uint32_t)((uint64_t)v >> 32);
                r[x + 1] = (uint32_t)v;
                break;
            default: fault("op %02X at %06X", op, (unsigned)(here - at));
            }
            continue;
        }
        const uint32_t ea = bd(g16(pc + 2));
        if (op == 0xD2) { mvc(ea, bd(g16(pc + 4)), b1 + 1); pc += 6; continue; }
        pc += 4;
        const uint32_t xa = (ea + (y ? r[y] : 0)) & A24; // RX
        switch (op) {
        case 0x40: p16(xa, r[x]); break;
        case 0x41: r[x] = xa; break;
        case 0x42: m[ga(xa)] = (uint8_t)r[x]; break;
        case 0x43: r[x] = (r[x] & 0xFFFFFF00u) | m[ga(xa)]; break;
        case 0x44:
            if (m[ga(xa)] != 0xD2) fault("EX");
            mvc(bd(g16(xa + 2)), bd(g16(xa + 4)), (m[xa + 1] | (x ? r[x] & 255 : 0)) + 1);
            break;
        case 0x47: if (x & (8u >> cc)) pc = xa; break;
        case 0x48: r[x] = (uint32_t)(int32_t)(int16_t)g16(xa); break;
        case 0x50: p32(xa, r[x]); break;
        case 0x58: r[x] = g32(xa); break;
        case 0x88: r[x] = (uint32_t)((uint64_t)r[x] >> (ea & 63)); break;
        case 0x89: r[x] = (uint32_t)((uint64_t)r[x] << (ea & 63)); break;
        case 0x8A: r[x] = (uint32_t)((int64_t)(int32_t)r[x] >> (ea & 63)); setcc((int32_t)r[x]); break;
        case 0x8E: {
            const int64_t v = (int64_t)((uint64_t)r[x] << 32 | r[x + 1]) >> (ea & 63);
            r[x] = (uint32_t)((uint64_t)v >> 32);
            r[x + 1] = (uint32_t)v;
            setcc(v);
            break;
        }
        case 0x90: case 0x98:
            for (uint32_t a = ea, i = x;; i = (i + 1) & 15, a += 4) {
                if (op == 0x90) p32(a, r[i]);
                else r[i] = g32(a);
                if (i == y) break;
            }
            break;
        case 0x92: m[ga(ea)] = (uint8_t)b1; break;
        case 0x95: cc = m[ga(ea)] == b1 ? 0 : m[ga(ea)] < b1 ? 1 : 2; break;
        case 0xB2:
            if (b1 != 5) fault("op B2%02X", b1);
            p32(ea, 0xC0DE0000u); // STCK
            p32(ea + 4, (uint32_t)steps);
            break;
        default: fault("op %02X at %06X", op, (unsigned)(here - at));
        }
    }
    return pc;
}

static void load(const char *path) {
    FILE *const f = fopen(path, "rb");
    uint8_t c[80];
    if (!f) fault("cannot open %s", path);
    while (fread(c, 1, 80, f) == 80) {
        const uint32_t a = at + ((uint32_t)c[5] << 16 | (uint32_t)c[6] << 8 | c[7]), n = (uint32_t)c[10] << 8 | c[11];
        if (c[1] == 0xC5 && c[2] == 0xE2) size = (uint32_t)c[29] << 16 | (uint32_t)c[30] << 8 | c[31];
        if (c[1] == 0xE3) {
            if (n > 56 || a + n > at + size) fault("TXT card");
            memcpy(m + ga(a), c + 16, n);
        }
        for (uint32_t k = 16; c[1] == 0xD9 && k < 16 + n; k += 8) {
            const uint32_t q = at + ((uint32_t)c[k + 5] << 16 | (uint32_t)c[k + 6] << 8 | c[k + 7]);
            if (c[k + 4] != 0x0C) fault("RLD card");
            p32(q, g32(q) + at);
        }
    }
    fclose(f);
    if (size == 0 || at + size > RECORD) fault("the program does not fit");
}

int main(int argc, char **argv) {
    const char *parm = "", *path = NULL;
    const uint32_t p = SA + 0x100;
    int cms = 0;
    at = 0x23008;
    memset(m, 0xA5, sizeof m); // 0 と決めつけないように
    for (int i = 1; i < argc; i++) {
        const char *const o = argv[i];
        if (strcmp(o, "-v") == 0) is_v = 1;
        else if (strcmp(o, "-cms") == 0) {
            uint32_t q = p;
            for (cms = 1, i++; i < argc && strcmp(argv[i], "--") != 0; i++, q += 8)
                for (uint32_t k = 0, e = 0; k < 8; k++) {
                    if (!argv[i][k]) e = 1;
                    const int ch = e ? ' ' : argv[i][k];
                    m[q + k] = to_ebcdic(ch >= 'a' && ch <= 'z' ? ch - 32 : ch);
                    if (e) { for (; k < 8; k++) m[q + k] = 0x40; }
                }
            memset(m + q, 0xFF, 8);
        } else if (o[0] == '-' && i + 1 < argc) {
            const char *const v = argv[++i];
            if (strcmp(o, "-parm") == 0) parm = v;
            else if (strcmp(o, "-sysin") == 0) sysin = fopen(v, "r");
            else if (strcmp(o, "-nodd") == 0 && n_nodd < 4) nodd[n_nodd++] = v;
            else if (strcmp(o, "-at") == 0) at = (uint32_t)strtoul(v, NULL, 16);
            else if (strcmp(o, "-region") == 0) region = (uint32_t)strtoul(v, NULL, 16);
            else fault("option %s", o);
        } else path = o;
    }
    if (!path) fault("no program");
    load(path);
    for (uint32_t i = 0; i < 16; i++) r[i] = 0x11110000u + i;
    r[1] = p; r[13] = SA; r[14] = RETURN; r[15] = at;
    if (!cms) {
        p32(p, 0x80000000u | (p + 16));
        p16(p + 16, (uint32_t)strlen(parm));
        for (uint32_t i = 0; parm[i]; i++) m[p + 18 + i] = to_ebcdic((unsigned char)parm[i]);
    }
    memcpy(r0, r, sizeof r);
    uint32_t pc = run(at);
    while (pc != RETURN) {
        if (pc != GET && pc != PUT) fault("branch to %06X", (unsigned)pc);
        pc = run(service(pc));
    }
    for (int i = 0; i < 15; i++)
        if (r[i] != r0[i]) fault("R%d = %08X is not restored", i, (unsigned)r[i]);
    for (int k = 0; k < 3; k++)
        if (files[k].open) fault("%s is still open", k_dd[k]);
    if (area_len) fault("%u bytes are not freed", (unsigned)area_len);
    return (int)r[15];
}
