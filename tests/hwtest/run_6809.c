// run_6809.c — sgcc の 6809 出力（フラット / OS-9 モジュール）を Linux で動かす試験用の道具
// 2027-01-01 (MIT License)
//
//   gcc -O2 -Wall -Wextra run_6809.c cpu6809.c -o run_6809
//   run_6809 [--org=0] [--io=0xE000] [--base=0xNNNN] [--data=0xNNNN] [--trace] [--steps=N] prog [引数...]
//
// CPU の部品（cpu6809.c / cpu6809.h）は sgnano の 6809 エミュレータと同じもの。こちらは試験用に、
// 入出力と OS-9 の呼び出しを厳しめに受ける。
//
// 先頭が 87CD なら OS-9 のモジュールとして扱い、頭の検査・CRC を確かめてから SWI2 の
// システムコールを受ける。位置独立を確かめるため、--base と --data で置き場所を変えられる。
// それ以外はフラットで、--org に置いて先頭から走らせ、--io の 8 バイトで入出力を受ける:
//   +0 状態（bit0 受信あり、bit1 送信できる、bit2 入力の終わり） +1 読む = 1 文字、書く = 標準出力
//   +2 読む = 1 文字を待つ、書く = 標準エラー +3 書く = 終了コードで止まる +4〜+7 ミリ秒（止まったまま 1 読むごとに進む）
// 未定義の命令・コード領域への書き込み・スタックのあふれは誤りとして止める。
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cpu6809.h"

static uint8_t M[65536];
static cpu6809_t cpu;
static uint16_t insn_pc;
#define A cpu.a
#define B cpu.b
#define X cpu.x
#define Y cpu.y
#define U cpu.u
#define S cpu.s
#define PC cpu.pc
#define CC cpu.cc
#define DP cpu.dp
static uint32_t ro_lo, ro_hi; // 書き込みを認めない範囲
static uint16_t sp_low;
static bool os9, trace;
static uint64_t steps, max_steps = 2000000000ull;
static int fds[32];

static void die(const char *why) {
    fflush(stdout);
    fprintf(stderr, "run_6809: %s at PC=%04X (A=%02X B=%02X X=%04X Y=%04X U=%04X S=%04X DP=%02X CC=%02X)\n",
            why, insn_pc, A, B, X, Y, U, S, DP, CC);
    exit(125);
}
static unsigned io_base = 0xE000;
static int io_ch = -2; // -2 = まだ読んでいない、-1 = 終わり
static uint8_t io_rd(unsigned r) {
    static uint32_t ms = 0x0001FFF0u, latch;
    if (r < 3u && io_ch == -2) { // 状態は待たずに見る。待つのは +2 を読んだときだけ
        struct pollfd pf = { .fd = 0, .events = POLLIN, .revents = 0 };
        if (r == 2u) fflush(stdout);
        if (r == 2u || poll(&pf, 1, 0) > 0) { uint8_t c; io_ch = read(0, &c, 1) == 1 ? c : -1; }
    }
    if (r == 0u) return (uint8_t)(2 | (io_ch >= 0 ? 1 : io_ch == -1 ? 4 : 0));
    if (r < 3u) { const uint8_t v = (uint8_t)(io_ch >= 0 ? io_ch : 0); if (io_ch >= 0) io_ch = -2; return v; }
    if (r == 3u) die("read from an I/O register that sgcc does not use");
    if (r == 4u) latch = ms += 7u;
    return (uint8_t)(latch >> ((7u - r) * 8u));
}
static void io_wr(unsigned r, uint8_t v) {
    if (r == 1u) { putchar(v); return; }
    if (r == 2u) { fputc(v, stderr); return; }
    if (r == 3u) { fflush(stdout); exit(v); }
    die("write to an I/O register that sgcc does not use");
}
static uint8_t rd(uint16_t a) { return (!os9 && a - io_base < 8u) ? io_rd(a - io_base) : M[a]; }
static void wr(uint16_t a, uint8_t v) {
    if (a >= ro_lo && a < ro_hi) die("write into the code area");
    if (!os9 && a - io_base < 8u) { io_wr(a - io_base, v); return; }
    M[a] = v;
}
static uint8_t bus_rd(void *ctx, uint16_t a) { (void)ctx; return rd(a); }
static void bus_wr(void *ctx, uint16_t a, uint8_t v) { (void)ctx; wr(a, v); }
static uint8_t f8(void) { return rd(PC++); }
static uint16_t getd(void) { return cpu6809_d(&cpu); }
static void setd(uint16_t v) { cpu6809_set_d(&cpu, v); }

// ---- 入出力の受け口 ----
static int host_open(const char *p, bool create, bool rdonly) {
    int k = 3;
    while (k < 32 && fds[k] >= 0) k++;
    if (k == 32) return -1;
    fds[k] = create ? open(p, O_RDWR | O_CREAT | O_EXCL, 0644) : open(p, rdonly ? O_RDONLY : O_RDWR);
    return fds[k] < 0 ? (fds[k] = -1) : k;
}
static long host_rw(unsigned h, uint16_t p, uint16_t n, bool w) {
    if (h >= 32 || fds[h] < 0) return -1;
    if ((uint32_t)p + n > 65536u) die("I/O buffer wraps around");
    if (w) return h == 1 ? (long)fwrite(M + p, 1, n, stdout) : write(fds[h], M + p, n);
    if (p < ro_hi && (uint32_t)p + n > ro_lo) die("read into the code area");
    return read(fds[h], M + p, n);
}
static void os9_path(uint16_t a, char *out, size_t cap) { // 終わりは、最後の字のビット 7 か、空白・制御の字
    size_t n = 0;
    while (M[a] == ' ') a++;
    for (; n + 1 < cap; a++) {
        const uint8_t c = M[a];
        if ((c & 0x7F) <= ' ') break;
        out[n++] = (char)(c & 0x7F);
        if (c & 0x80) break;
    }
    out[n] = '\0';
}
static unsigned os9_data, os9_top; // データ領域
static void os9_ret(int err) { if (err) { B = (uint8_t)err; CC |= CPU6809_C; } else CC &= (uint8_t)~CPU6809_C; }
static void os9_call(void) {
    const uint8_t code = f8();
    char path[256];
    switch (code) {
    case 0x06: fflush(stdout); exit(B); // F$Exit
    case 0x07: { // F$Mem（上へだけ伸びる。モジュールに当たるまで）
        const unsigned want = getd(), top = (os9_data + want + 255u) & ~255u;
        if (want) {
            const unsigned lim = (ro_lo > os9_data) ? ro_lo : 0xFF00u;
            if (top < S || top > lim) { os9_ret(207); return; }
            os9_top = top;
        }
        setd((uint16_t)(os9_top - os9_data));
        Y = (uint16_t)os9_top;
        os9_ret(0);
        return;
    }
    case 0x83: case 0x84: { // I$Create / I$Open
        os9_path(X, path, sizeof path);
        const int h = host_open(path, code == 0x83, (A & 2) == 0);
        if (h >= 0) { A = (uint8_t)h; X = (uint16_t)(X + strlen(path)); }
        os9_ret(h >= 0 ? 0 : (code == 0x83 && errno == EEXIST) ? 218 : 216);
        return;
    }
    case 0x87: os9_path(X, path, sizeof path); os9_ret(unlink(path) < 0 ? 216 : 0); return; // I$Delete
    case 0x88: // I$Seek
        os9_ret(A >= 32 || fds[A] < 0 || lseek(fds[A], ((long)X << 16) | U, SEEK_SET) < 0 ? 201 : 0);
        return;
    case 0x89: case 0x8A: { // I$Read / I$Write
        const long r = host_rw(A, X, Y, code == 0x8A);
        if (r < 0) { os9_ret(201); return; }
        if (code == 0x89 && r == 0 && Y != 0) { os9_ret(211); return; } // E$EOF
        Y = (uint16_t)r;
        os9_ret(0);
        return;
    }
    case 0x8B: { // I$ReadLn（CR まで）
        uint16_t n = 0;
        if (A >= 32 || fds[A] < 0) { os9_ret(201); return; }
        while (n < Y) {
            uint8_t ch = 0;
            if (read(fds[A], &ch, 1) != 1) break;
            if (ch == '\n') ch = '\r';
            wr((uint16_t)(X + n), ch);
            n++;
            if (ch == '\r') break;
        }
        if (n == 0) { os9_ret(211); return; }
        Y = n;
        os9_ret(0);
        return;
    }
    case 0x8C: { // I$WritLn（CR まで。CR は改行にして出す）
        uint16_t n = 0;
        while (n < Y && M[(uint16_t)(X + n++)] != '\r') {}
        for (uint16_t i = 0; i < n; i++) { const uint8_t c = M[(uint16_t)(X + i)]; const char o = (char)(c == '\r' ? '\n' : c); if (A >= 32 || fds[A] < 0 || (A == 1 ? putchar(o) == EOF : write(fds[A], &o, 1) != 1)) { os9_ret(201); return; } }
        Y = n;
        os9_ret(0);
        return;
    }
    case 0x8F: // I$Close
        if (A >= 32 || fds[A] < 0) { os9_ret(201); return; }
        if (A > 2) close(fds[A]);
        fds[A] = -1;
        os9_ret(0);
        return;
    case 0x15: // F$Time
        for (int i = 0; i < 6; i++) wr((uint16_t)(X + i), (uint8_t)(i == 0 ? 127 : 1));
        os9_ret(0);
        return;
    default: fprintf(stderr, "run_6809: OS-9 call $%02X\n", code); die("unsupported OS-9 system call");
    }
}
static bool on_swi(void *ctx, int n) {
    (void)ctx;
    if (n != 2 || !os9) die("unexpected SWI / SWI2 / SWI3");
    os9_call();
    return true;
}

static void load_os9(const uint8_t *m, size_t n, uint16_t base, uint16_t data, int argc, char **argv) {
    uint8_t parity = 0;
    uint32_t crc = 0xFFFFFF;
    const size_t size = (size_t)((m[2] << 8) | m[3]);
    for (int i = 0; i < 9; i++) parity ^= m[i];
    if (parity != 0xFF) { fprintf(stderr, "run_6809: OS-9 header parity\n"); exit(124); }
    if (size != n) { fprintf(stderr, "run_6809: OS-9 module size %zu != file %zu\n", size, n); exit(124); }
    for (size_t i = 0; i < n; i++) { // CRC-24（800063h）を 1 ビットずつ
        crc ^= (uint32_t)m[i] << 16;
        for (int k = 0; k < 8; k++) crc = (crc & 0x800000u) ? ((crc << 1) ^ 0x800063u) & 0xFFFFFFu : (crc << 1) & 0xFFFFFFu;
    }
    if (crc != 0x800FE3u) { fprintf(stderr, "run_6809: OS-9 module CRC %06X\n", crc); exit(124); }
    if ((m[6] & 0xF0) != 0x10 || (m[6] & 0x0F) != 1) { fprintf(stderr, "run_6809: not a 6809 program module\n"); exit(124); }
    const uint16_t exec = (uint16_t)((m[9] << 8) | m[10]), need = (uint16_t)((m[11] << 8) | m[12]);
    char parm[512];
    size_t pl = 0;
    for (int i = 0; i < argc; i++) pl += (size_t)snprintf(parm + pl, sizeof parm - pl, "%s%s", i ? " " : "", argv[i]);
    parm[pl++] = '\r';
    memcpy(M + base, m, n);
    ro_lo = base; ro_hi = (uint32_t)(base + n);
    const uint32_t total = (need + (uint32_t)pl + 255u) & ~255u;
    if (data & 0xFF) { fprintf(stderr, "run_6809: data must be page aligned\n"); exit(124); }
    if (data + total > 0xFF00u || (data < ro_hi && data + total > ro_lo)) { fprintf(stderr, "run_6809: no room for the data area\n"); exit(124); }
    for (uint32_t i = 0; i < total; i++) M[data + i] = (uint8_t)(0xA5 + i * 7); // OS-9 は 0 にしてくれない
    U = data; DP = (uint8_t)(data >> 8); Y = (uint16_t)(data + total);
    X = (uint16_t)(Y - pl); S = X;
    setd((uint16_t)pl);
    memcpy(M + X, parm, pl);
    PC = (uint16_t)(base + exec);
    sp_low = data;
    os9_data = data;
    os9_top = data + total;
}

int main(int argc, char **argv) {
    unsigned org = 0, base = 0x9000, data = 0x0400;
    int a = 1;
    for (; a < argc && strncmp(argv[a], "--", 2) == 0; a++) {
        if (strncmp(argv[a], "--org=", 6) == 0) org = (unsigned)strtoul(argv[a] + 6, NULL, 0);
        else if (strncmp(argv[a], "--base=", 7) == 0) base = (unsigned)strtoul(argv[a] + 7, NULL, 0);
        else if (strncmp(argv[a], "--data=", 7) == 0) data = (unsigned)strtoul(argv[a] + 7, NULL, 0);
        else if (strncmp(argv[a], "--io=", 5) == 0) io_base = (unsigned)strtoul(argv[a] + 5, NULL, 0);
        else if (strncmp(argv[a], "--steps=", 8) == 0) max_steps = strtoull(argv[a] + 8, NULL, 0);
        else if (strcmp(argv[a], "--trace") == 0) trace = true;
    }
    if (a >= argc) { fprintf(stderr, "usage: run_6809 [--org=N] [--io=N] [--base=N] [--data=N] [--trace] prog [args]\n"); return 2; }
    static uint8_t img[65536];
    cpu6809_init(&cpu, bus_rd, bus_wr, NULL);
    cpu.swi = on_swi;
    FILE *f = fopen(argv[a], "rb");
    if (!f) { perror(argv[a]); return 2; }
    const size_t n = fread(img, 1, sizeof img, f);
    fclose(f);
    for (int i = 0; i < 32; i++) fds[i] = i < 3 ? i : -1;
    if (n > 13 && img[0] == 0x87 && img[1] == 0xCD) {
        os9 = true;
        if (base + n > 0xFF00u) base = (unsigned)((0xFF00u - n) & ~0xFFu);
        load_os9(img, n, (uint16_t)base, (uint16_t)data, argc - a - 1, argv + a + 1);
    } else {
        if (org + n > 0x10000u) { fprintf(stderr, "run_6809: image does not fit\n"); return 2; }
        for (unsigned i = 0; i < 65536; i++) M[i] = (uint8_t)(0xA5 + i * 7);
        memcpy(M + org, img, n);
        PC = (uint16_t)org; S = 0x5555; DP = 0x55;
        sp_low = 0;
    }
    for (;;) {
        if (trace) fprintf(stderr, "%04X: %02X %02X %02X %02X  D=%02X%02X X=%04X Y=%04X U=%04X S=%04X CC=%02X\n", PC, M[PC],
                           M[(uint16_t)(PC + 1)], M[(uint16_t)(PC + 2)], M[(uint16_t)(PC + 3)], A, B, X, Y, U, S, CC);
        insn_pc = PC;
        (void)cpu6809_step(&cpu);
        if (cpu.illegal) die("undefined opcode or operand");
        if (S < sp_low) die("stack below the data area");
        if (++steps > max_steps) die("too many steps");
    }
}
