// fdis_x64.inc — x86-64（ロングモード）の逆アセンブラ。fdisasm.c から読み込む
// 2027-01-01 (MIT License)
// 書き方は i386 の版と同じ Intel 形式。RIP 相対は指す先の番地を [rel ...] で出す

typedef struct {
    const uint8_t *p;
    uint32_t n, i, addr;
    uint8_t rex, rep, seg; // rep: 0 / F2 / F3
    bool op16, a32, lock, bad;
    uint8_t mod, reg, rm;
    bool mem, rip;
    bool ia32; // 32 ビットのコード（SSE2 以降の命令だけをここで読む）
    int8_t base, index;
    uint8_t scale;
    int32_t disp;
} x64d_t;

typedef struct {
    uint16_t op;  // 上位バイトは表（1 = 0F、2 = 0F 38、3 = 0F 3A）
    uint8_t pfx;  // 0 / 66 / F3 / F2。1 はどれでも
    const char *name, *fmt;
} x64d_ent_t;
// 引数の書き方: V/U = xmm（reg / rm）、P/N = mm（reg / rm）、W = xmm か記憶、Q = mm か記憶、
// G = 汎用（reg）、E = 汎用か記憶、X = 32 ビット汎用か記憶、M = 記憶だけ、I = 即値 8 ビット。
// 2 文字目は大きさ（b w d q o、y = REX.W で 8/4、v = 命令の幅、0 = 書かない）
static const x64d_ent_t k_x64d[] = {
    {0x110, 0, "movups", "Vo,Wo"}, {0x110, 0x66, "movupd", "Vo,Wo"}, {0x110, 0xF3, "movss", "Vo,Wd"}, {0x110, 0xF2, "movsd", "Vo,Wq"},
    {0x111, 0, "movups", "Wo,Vo"}, {0x111, 0x66, "movupd", "Wo,Vo"}, {0x111, 0xF3, "movss", "Wd,Vo"}, {0x111, 0xF2, "movsd", "Wq,Vo"},
    {0x112, 0, "movlps", "Vo,Mq"}, {0x112, 0x66, "movlpd", "Vo,Mq"}, {0x112, 0xF3, "movsldup", "Vo,Wo"}, {0x112, 0xF2, "movddup", "Vo,Wq"},
    {0x113, 0, "movlps", "Mq,Vo"}, {0x113, 0x66, "movlpd", "Mq,Vo"},
    {0x114, 0, "unpcklps", "Vo,Wo"}, {0x114, 0x66, "unpcklpd", "Vo,Wo"}, {0x115, 0, "unpckhps", "Vo,Wo"}, {0x115, 0x66, "unpckhpd", "Vo,Wo"},
    {0x116, 0, "movhps", "Vo,Mq"}, {0x116, 0x66, "movhpd", "Vo,Mq"}, {0x116, 0xF3, "movshdup", "Vo,Wo"},
    {0x117, 0, "movhps", "Mq,Vo"}, {0x117, 0x66, "movhpd", "Mq,Vo"},
    {0x128, 0, "movaps", "Vo,Wo"}, {0x128, 0x66, "movapd", "Vo,Wo"}, {0x129, 0, "movaps", "Wo,Vo"}, {0x129, 0x66, "movapd", "Wo,Vo"},
    {0x12A, 0, "cvtpi2ps", "Vo,Qq"}, {0x12A, 0x66, "cvtpi2pd", "Vo,Qq"}, {0x12A, 0xF3, "cvtsi2ss", "Vo,Ey"}, {0x12A, 0xF2, "cvtsi2sd", "Vo,Ey"},
    {0x12B, 0, "movntps", "Mo,Vo"}, {0x12B, 0x66, "movntpd", "Mo,Vo"}, {0x12B, 0xF3, "movntss", "Md,Vo"}, {0x12B, 0xF2, "movntsd", "Mq,Vo"},
    {0x12C, 0, "cvttps2pi", "Pq,Wq"}, {0x12C, 0x66, "cvttpd2pi", "Pq,Wo"}, {0x12C, 0xF3, "cvttss2si", "Gy,Wd"}, {0x12C, 0xF2, "cvttsd2si", "Gy,Wq"},
    {0x12D, 0, "cvtps2pi", "Pq,Wq"}, {0x12D, 0x66, "cvtpd2pi", "Pq,Wo"}, {0x12D, 0xF3, "cvtss2si", "Gy,Wd"}, {0x12D, 0xF2, "cvtsd2si", "Gy,Wq"},
    {0x12E, 0, "ucomiss", "Vo,Wd"}, {0x12E, 0x66, "ucomisd", "Vo,Wq"}, {0x12F, 0, "comiss", "Vo,Wd"}, {0x12F, 0x66, "comisd", "Vo,Wq"},
    {0x150, 0, "movmskps", "Gd,Uo"}, {0x150, 0x66, "movmskpd", "Gd,Uo"},
    {0x151, 0, "sqrtps", "Vo,Wo"}, {0x151, 0x66, "sqrtpd", "Vo,Wo"}, {0x151, 0xF3, "sqrtss", "Vo,Wd"}, {0x151, 0xF2, "sqrtsd", "Vo,Wq"},
    {0x152, 0, "rsqrtps", "Vo,Wo"}, {0x152, 0xF3, "rsqrtss", "Vo,Wd"}, {0x153, 0, "rcpps", "Vo,Wo"}, {0x153, 0xF3, "rcpss", "Vo,Wd"},
    {0x154, 0, "andps", "Vo,Wo"}, {0x154, 0x66, "andpd", "Vo,Wo"}, {0x155, 0, "andnps", "Vo,Wo"}, {0x155, 0x66, "andnpd", "Vo,Wo"},
    {0x156, 0, "orps", "Vo,Wo"}, {0x156, 0x66, "orpd", "Vo,Wo"}, {0x157, 0, "xorps", "Vo,Wo"}, {0x157, 0x66, "xorpd", "Vo,Wo"},
#define X64D_ARITH(op, nm) {op, 0, nm "ps", "Vo,Wo"}, {op, 0x66, nm "pd", "Vo,Wo"}, {op, 0xF3, nm "ss", "Vo,Wd"}, {op, 0xF2, nm "sd", "Vo,Wq"}
    X64D_ARITH(0x158, "add"), X64D_ARITH(0x159, "mul"), X64D_ARITH(0x15C, "sub"), X64D_ARITH(0x15D, "min"),
    X64D_ARITH(0x15E, "div"), X64D_ARITH(0x15F, "max"),
#undef X64D_ARITH
    {0x15A, 0, "cvtps2pd", "Vo,Wq"}, {0x15A, 0x66, "cvtpd2ps", "Vo,Wo"}, {0x15A, 0xF3, "cvtss2sd", "Vo,Wd"}, {0x15A, 0xF2, "cvtsd2ss", "Vo,Wq"},
    {0x15B, 0, "cvtdq2ps", "Vo,Wo"}, {0x15B, 0x66, "cvtps2dq", "Vo,Wo"}, {0x15B, 0xF3, "cvttps2dq", "Vo,Wo"},
// MMX と SSE2 の両方にある整数命令
#define X64D_INT(op, nm) {op, 0, nm, "Pq,Qq"}, {op, 0x66, nm, "Vo,Wo"}
    {0x160, 0, "punpcklbw", "Pq,Qd"}, {0x160, 0x66, "punpcklbw", "Vo,Wo"}, {0x161, 0, "punpcklwd", "Pq,Qd"}, {0x161, 0x66, "punpcklwd", "Vo,Wo"},
    {0x162, 0, "punpckldq", "Pq,Qd"}, {0x162, 0x66, "punpckldq", "Vo,Wo"},
    X64D_INT(0x163, "packsswb"), X64D_INT(0x164, "pcmpgtb"), X64D_INT(0x165, "pcmpgtw"), X64D_INT(0x166, "pcmpgtd"),
    X64D_INT(0x167, "packuswb"), X64D_INT(0x168, "punpckhbw"), X64D_INT(0x169, "punpckhwd"), X64D_INT(0x16A, "punpckhdq"),
    X64D_INT(0x16B, "packssdw"), {0x16C, 0x66, "punpcklqdq", "Vo,Wo"}, {0x16D, 0x66, "punpckhqdq", "Vo,Wo"},
    {0x16F, 0, "movq", "Pq,Qq"}, {0x16F, 0x66, "movdqa", "Vo,Wo"}, {0x16F, 0xF3, "movdqu", "Vo,Wo"},
    {0x170, 0, "pshufw", "Pq,Qq,I"}, {0x170, 0x66, "pshufd", "Vo,Wo,I"}, {0x170, 0xF3, "pshufhw", "Vo,Wo,I"}, {0x170, 0xF2, "pshuflw", "Vo,Wo,I"},
    X64D_INT(0x174, "pcmpeqb"), X64D_INT(0x175, "pcmpeqw"), X64D_INT(0x176, "pcmpeqd"), {0x177, 0, "emms", ""},
    {0x178, 0x66, "extrq", "Uo,I,I"}, {0x178, 0xF2, "insertq", "Vo,Uo,I,I"}, {0x179, 0x66, "extrq", "Vo,Uo"}, {0x179, 0xF2, "insertq", "Vo,Uo"},
    {0x17C, 0x66, "haddpd", "Vo,Wo"}, {0x17C, 0xF2, "haddps", "Vo,Wo"}, {0x17D, 0x66, "hsubpd", "Vo,Wo"}, {0x17D, 0xF2, "hsubps", "Vo,Wo"},
    {0x17E, 0xF3, "movq", "Vo,Wq"}, {0x17F, 0, "movq", "Qq,Pq"}, {0x17F, 0x66, "movdqa", "Wo,Vo"}, {0x17F, 0xF3, "movdqu", "Wo,Vo"},
    {0x1C3, 0, "movnti", "My,Gy"}, {0x1C4, 0, "pinsrw", "Pq,Xw,I"}, {0x1C4, 0x66, "pinsrw", "Vo,Xw,I"},
    {0x1C5, 0, "pextrw", "Gd,Nq,I"}, {0x1C5, 0x66, "pextrw", "Gd,Uo,I"}, {0x1C6, 0, "shufps", "Vo,Wo,I"}, {0x1C6, 0x66, "shufpd", "Vo,Wo,I"},
    {0x1D0, 0x66, "addsubpd", "Vo,Wo"}, {0x1D0, 0xF2, "addsubps", "Vo,Wo"},
    X64D_INT(0x1D1, "psrlw"), X64D_INT(0x1D2, "psrld"), X64D_INT(0x1D3, "psrlq"), X64D_INT(0x1D4, "paddq"), X64D_INT(0x1D5, "pmullw"),
    {0x1D6, 0x66, "movq", "Wq,Vo"}, {0x1D6, 0xF3, "movq2dq", "Vo,Nq"}, {0x1D6, 0xF2, "movdq2q", "Pq,Uo"},
    {0x1D7, 0, "pmovmskb", "Gd,Nq"}, {0x1D7, 0x66, "pmovmskb", "Gd,Uo"},
    X64D_INT(0x1D8, "psubusb"), X64D_INT(0x1D9, "psubusw"), X64D_INT(0x1DA, "pminub"), X64D_INT(0x1DB, "pand"), X64D_INT(0x1DC, "paddusb"),
    X64D_INT(0x1DD, "paddusw"), X64D_INT(0x1DE, "pmaxub"), X64D_INT(0x1DF, "pandn"), X64D_INT(0x1E0, "pavgb"), X64D_INT(0x1E1, "psraw"),
    X64D_INT(0x1E2, "psrad"), X64D_INT(0x1E3, "pavgw"), X64D_INT(0x1E4, "pmulhuw"), X64D_INT(0x1E5, "pmulhw"),
    {0x1E6, 0x66, "cvttpd2dq", "Vo,Wo"}, {0x1E6, 0xF3, "cvtdq2pd", "Vo,Wq"}, {0x1E6, 0xF2, "cvtpd2dq", "Vo,Wo"},
    {0x1E7, 0, "movntq", "Mq,Pq"}, {0x1E7, 0x66, "movntdq", "Mo,Vo"},
    X64D_INT(0x1E8, "psubsb"), X64D_INT(0x1E9, "psubsw"), X64D_INT(0x1EA, "pminsw"), X64D_INT(0x1EB, "por"), X64D_INT(0x1EC, "paddsb"),
    X64D_INT(0x1ED, "paddsw"), X64D_INT(0x1EE, "pmaxsw"), X64D_INT(0x1EF, "pxor"), {0x1F0, 0xF2, "lddqu", "Vo,Mo"},
    X64D_INT(0x1F1, "psllw"), X64D_INT(0x1F2, "pslld"), X64D_INT(0x1F3, "psllq"), X64D_INT(0x1F4, "pmuludq"), X64D_INT(0x1F5, "pmaddwd"),
    X64D_INT(0x1F6, "psadbw"), {0x1F7, 0, "maskmovq", "Pq,Nq"}, {0x1F7, 0x66, "maskmovdqu", "Vo,Uo"},
    X64D_INT(0x1F8, "psubb"), X64D_INT(0x1F9, "psubw"), X64D_INT(0x1FA, "psubd"), X64D_INT(0x1FB, "psubq"), X64D_INT(0x1FC, "paddb"),
    X64D_INT(0x1FD, "paddw"), X64D_INT(0x1FE, "paddd"),
    // SSSE3
    X64D_INT(0x200, "pshufb"), X64D_INT(0x201, "phaddw"), X64D_INT(0x202, "phaddd"), X64D_INT(0x203, "phaddsw"), X64D_INT(0x204, "pmaddubsw"),
    X64D_INT(0x205, "phsubw"), X64D_INT(0x206, "phsubd"), X64D_INT(0x207, "phsubsw"), X64D_INT(0x208, "psignb"), X64D_INT(0x209, "psignw"),
    X64D_INT(0x20A, "psignd"), X64D_INT(0x20B, "pmulhrsw"), X64D_INT(0x21C, "pabsb"), X64D_INT(0x21D, "pabsw"), X64D_INT(0x21E, "pabsd"),
    {0x30F, 0, "palignr", "Pq,Qq,I"}, {0x30F, 0x66, "palignr", "Vo,Wo,I"},
#undef X64D_INT
    // SSE4.1
    {0x210, 0x66, "pblendvb", "Vo,Wo"}, {0x214, 0x66, "blendvps", "Vo,Wo"}, {0x215, 0x66, "blendvpd", "Vo,Wo"}, {0x217, 0x66, "ptest", "Vo,Wo"},
    {0x220, 0x66, "pmovsxbw", "Vo,Wq"}, {0x221, 0x66, "pmovsxbd", "Vo,Wd"}, {0x222, 0x66, "pmovsxbq", "Vo,Ww"}, {0x223, 0x66, "pmovsxwd", "Vo,Wq"},
    {0x224, 0x66, "pmovsxwq", "Vo,Wd"}, {0x225, 0x66, "pmovsxdq", "Vo,Wq"}, {0x228, 0x66, "pmuldq", "Vo,Wo"}, {0x229, 0x66, "pcmpeqq", "Vo,Wo"},
    {0x22A, 0x66, "movntdqa", "Vo,Mo"}, {0x22B, 0x66, "packusdw", "Vo,Wo"},
    {0x230, 0x66, "pmovzxbw", "Vo,Wq"}, {0x231, 0x66, "pmovzxbd", "Vo,Wd"}, {0x232, 0x66, "pmovzxbq", "Vo,Ww"}, {0x233, 0x66, "pmovzxwd", "Vo,Wq"},
    {0x234, 0x66, "pmovzxwq", "Vo,Wd"}, {0x235, 0x66, "pmovzxdq", "Vo,Wq"}, {0x237, 0x66, "pcmpgtq", "Vo,Wo"},
    {0x238, 0x66, "pminsb", "Vo,Wo"}, {0x239, 0x66, "pminsd", "Vo,Wo"}, {0x23A, 0x66, "pminuw", "Vo,Wo"}, {0x23B, 0x66, "pminud", "Vo,Wo"},
    {0x23C, 0x66, "pmaxsb", "Vo,Wo"}, {0x23D, 0x66, "pmaxsd", "Vo,Wo"}, {0x23E, 0x66, "pmaxuw", "Vo,Wo"}, {0x23F, 0x66, "pmaxud", "Vo,Wo"},
    {0x240, 0x66, "pmulld", "Vo,Wo"}, {0x241, 0x66, "phminposuw", "Vo,Wo"},
    {0x308, 0x66, "roundps", "Vo,Wo,I"}, {0x309, 0x66, "roundpd", "Vo,Wo,I"}, {0x30A, 0x66, "roundss", "Vo,Wd,I"}, {0x30B, 0x66, "roundsd", "Vo,Wq,I"},
    {0x30C, 0x66, "blendps", "Vo,Wo,I"}, {0x30D, 0x66, "blendpd", "Vo,Wo,I"}, {0x30E, 0x66, "pblendw", "Vo,Wo,I"},
    {0x314, 0x66, "pextrb", "Xb,Vo,I"}, {0x315, 0x66, "pextrw", "Xw,Vo,I"}, {0x317, 0x66, "extractps", "Xd,Vo,I"},
    {0x320, 0x66, "pinsrb", "Vo,Xb,I"}, {0x321, 0x66, "insertps", "Vo,Wd,I"},
    {0x340, 0x66, "dpps", "Vo,Wo,I"}, {0x341, 0x66, "dppd", "Vo,Wo,I"}, {0x342, 0x66, "mpsadbw", "Vo,Wo,I"},
    // SSE4.2
    {0x360, 0x66, "pcmpestrm", "Vo,Wo,I"}, {0x361, 0x66, "pcmpestri", "Vo,Wo,I"}, {0x362, 0x66, "pcmpistrm", "Vo,Wo,I"}, {0x363, 0x66, "pcmpistri", "Vo,Wo,I"},
    // AES・PCLMUL
    {0x344, 0x66, "pclmulqdq", "Vo,Wo,I"}, {0x2DB, 0x66, "aesimc", "Vo,Wo"}, {0x2DC, 0x66, "aesenc", "Vo,Wo"}, {0x2DD, 0x66, "aesenclast", "Vo,Wo"},
    {0x2DE, 0x66, "aesdec", "Vo,Wo"}, {0x2DF, 0x66, "aesdeclast", "Vo,Wo"}, {0x3DF, 0x66, "aeskeygenassist", "Vo,Wo,I"},
};

static uint8_t x64d_u8(x64d_t *d) {
    if (d->i >= d->n) { d->bad = true; return 0; }
    return d->p[d->i++];
}
static uint32_t x64d_imm(x64d_t *d, int sz) {
    uint32_t v = 0;
    for (int k = 0; k < sz; k++) v |= (uint32_t)x64d_u8(d) << (8 * k);
    return v;
}
static const char *x64d_gpr(char *b, unsigned r, int sz, bool rex) {
    static const char *const r8l[8] = {"al", "cl", "dl", "bl", "ah", "ch", "dh", "bh"};
    static const char *const lo[8] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di"};
    r &= 15u;
    if (r >= 8u) sprintf(b, "r%u%s", r, sz == 8 ? "" : sz == 4 ? "d" : sz == 2 ? "w" : "b");
    else if (sz == 1 && r < 4u) strcpy(b, r8l[r]);
    else if (sz == 1) { if (rex) sprintf(b, "%sl", lo[r]); else strcpy(b, r8l[r]); }
    else sprintf(b, "%s%s", sz == 8 ? "r" : sz == 4 ? "e" : "", lo[r]);
    return b;
}
static void x64d_modrm(x64d_t *d) {
    const uint8_t m = x64d_u8(d);
    d->mod = (uint8_t)(m >> 6);
    d->reg = (uint8_t)(((m >> 3) & 7u) | ((d->rex & 4u) << 1));
    d->rm = (uint8_t)(m & 7u);
    d->mem = (d->mod != 3u);
    d->base = d->index = -1;
    d->disp = 0;
    d->rip = false;
    if (!d->mem) { d->rm |= (uint8_t)((d->rex & 1u) << 3); return; }
    int dsz = (d->mod == 1u) ? 1 : (d->mod == 2u) ? 4 : 0;
    if (d->rm == 4u) {
        const uint8_t s = x64d_u8(d);
        const int ix = ((s >> 3) & 7) | ((d->rex & 2) << 2);
        d->scale = (uint8_t)(1u << (s >> 6));
        if (ix != 4) d->index = (int8_t)ix;
        if ((s & 7u) == 5u && d->mod == 0u) dsz = 4;
        else d->base = (int8_t)((s & 7u) | ((d->rex & 1u) << 3));
    } else if (d->rm == 5u && d->mod == 0u) {
        d->rip = !d->ia32;
        dsz = 4;
    } else {
        d->base = (int8_t)(d->rm | ((d->rex & 1u) << 3));
    }
    if (dsz == 1) d->disp = (int8_t)x64d_u8(d);
    else if (dsz == 4) d->disp = (int32_t)x64d_imm(d, 4);
}
// 番地の書き方。RIP 相対は命令の終わりが決まってから（即値を読んだ後で）呼ぶ
static const char *x64d_mem(x64d_t *d, char *b, int sz) {
    static const char *const sg[] = {"es:", "cs:", "ss:", "ds:", "fs:", "gs:"};
    char r[8];
    char *o = b;
    o += sprintf(o, "%s", sz == 1 ? "byte ptr " : sz == 2 ? "word ptr " : sz == 4 ? "dword ptr " : sz == 8 ? "qword ptr "
                        : sz == 10 ? "tbyte ptr " : sz == 16 ? "xmmword ptr " : "");
    if (d->seg) o += sprintf(o, "%s", sg[d->seg - 1]);
    *o++ = '[';
    if (d->rip) {
        sprintf(o, "rel %08Xh]", (unsigned)(d->addr + d->i + (uint32_t)d->disp));
        return b;
    }
    bool any = false;
    if (d->base >= 0) { o += sprintf(o, "%s", x64d_gpr(r, (unsigned)d->base, d->a32 ? 4 : 8, true)); any = true; }
    if (d->index >= 0) {
        o += sprintf(o, "%s%s", any ? "+" : "", x64d_gpr(r, (unsigned)d->index, d->a32 ? 4 : 8, true));
        if (d->scale > 1u) o += sprintf(o, "*%u", (unsigned)d->scale);
        any = true;
    }
    if (!any) o += sprintf(o, "%Xh", (unsigned)d->disp);
    else if (d->disp < 0) o += sprintf(o, "-%Xh", (unsigned)(0u - (uint32_t)d->disp));
    else if (d->disp > 0) o += sprintf(o, "+%Xh", (unsigned)d->disp);
    strcpy(o, "]");
    return b;
}
static const char *x64d_rm(x64d_t *d, char *b, int sz) {
    return d->mem ? x64d_mem(d, b, sz) : x64d_gpr(b, d->rm, sz, d->rex != 0);
}
static int x64d_isz(const x64d_t *d) { return (d->rex & 8u) ? 8 : d->op16 ? 2 : 4; }

// 表の書き方に沿って引数を並べる
static void x64d_args(x64d_t *d, char *o, size_t cap, const char *name, const char *fmt) {
    uint8_t im[2] = {0, 0};
    int ni = 0;
    for (const char *f = fmt; *f; f++)
        if (*f == 'I') im[ni++ & 1] = x64d_u8(d);
    ni = 0;
    size_t k = (size_t)snprintf(o, cap, "%s", name);
    bool first = true;
    for (const char *f = fmt; *f && k < cap;) {
        char b[64];
        const char c = *f++;
        int sz = 0;
        if (c != 'I') {
            const char s = *f++;
            sz = s == 'b' ? 1 : s == 'w' ? 2 : s == 'd' ? 4 : s == 'q' ? 8 : s == 'o' ? 16
               : s == 'y' ? ((d->rex & 8u) ? 8 : 4) : s == 'v' ? x64d_isz(d) : 0;
        }
        if (*f == ',') f++;
        switch (c) {
        case 'V': sprintf(b, "xmm%u", d->reg); break;
        case 'P': sprintf(b, "mm%u", d->reg & 7u); break;
        case 'G': x64d_gpr(b, d->reg, sz, d->rex != 0); break;
        case 'U': case 'N': case 'M':
            if (d->mem != (c == 'M')) { d->bad = true; return; }
            if (c == 'M') x64d_mem(d, b, sz);
            else if (c == 'U') sprintf(b, "xmm%u", d->rm);
            else sprintf(b, "mm%u", d->rm & 7u);
            break;
        case 'W': if (d->mem) x64d_mem(d, b, sz); else sprintf(b, "xmm%u", d->rm); break;
        case 'Q': if (d->mem) x64d_mem(d, b, sz); else sprintf(b, "mm%u", d->rm & 7u); break;
        case 'X': if (d->mem) x64d_mem(d, b, sz); else x64d_gpr(b, d->rm, 4, true); break;
        case 'E': x64d_rm(d, b, sz); break;
        default: sprintf(b, "%02Xh", im[ni++ & 1]); break;
        }
        k += (size_t)snprintf(o + k, cap - k, "%s%s", first ? " " : ", ", b);
        first = false;
    }
}

static const char *const k_x64d_cc[16] = {"o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g"};

static void x64d_x87(x64d_t *d, uint8_t op, char *o, size_t cap) {
    static const char *const ar[8] = {"fadd", "fmul", "fcom", "fcomp", "fsub", "fsubr", "fdiv", "fdivr"};
    static const char *const ia[8] = {"fiadd", "fimul", "ficom", "ficomp", "fisub", "fisubr", "fidiv", "fidivr"};
    static const char *const m9[8] = {"fld", NULL, "fst", "fstp", "fldenv", "fldcw", "fnstenv", "fnstcw"};
    static const char *const mb[8] = {"fild", "fisttp", "fist", "fistp", NULL, "fld", NULL, "fstp"};
    static const char *const md[8] = {"fld", "fisttp", "fst", "fstp", "frstor", NULL, "fnsave", "fnstsw"};
    static const char *const mf[8] = {"fild", "fisttp", "fist", "fistp", "fbld", "fild", "fbstp", "fistp"};
    x64d_modrm(d);
    const unsigned g = d->reg & 7u, r = d->rm & 7u;
    char b[64];
    if (d->mem) {
        const char *nm = NULL;
        int sz = 4;
        switch (op & 7u) {
        case 0: nm = ar[g]; break;
        case 1: nm = m9[g]; sz = (g < 4u) ? 4 : (g & 1u) ? 2 : 0; break;
        case 2: nm = ia[g]; break;
        case 3: nm = mb[g]; sz = (g >= 5u) ? 10 : 4; break;
        case 4: nm = ar[g]; sz = 8; break;
        case 5: nm = md[g]; sz = (g < 4u) ? 8 : (g == 7u) ? 2 : 0; break;
        case 6: nm = ia[g]; sz = 2; break;
        default: nm = mf[g]; sz = (g < 4u) ? 2 : (g & 1u) ? 8 : 10; break;
        }
        if (!nm) { d->bad = true; return; }
        snprintf(o, cap, "%s %s", nm, x64d_mem(d, b, sz));
        return;
    }
    static const char *const d9[32] = {
        "fchs", "fabs", NULL, NULL, "ftst", "fxam", NULL, NULL, "fld1", "fldl2t", "fldl2e", "fldpi", "fldlg2", "fldln2", "fldz", NULL,
        "f2xm1", "fyl2x", "fptan", "fpatan", "fxtract", "fprem1", "fdecstp", "fincstp", "fprem", "fyl2xp1", "fsqrt", "fsincos", "frndint", "fscale", "fsin", "fcos"};
    const unsigned low = (g & 3u) * 8u + r;
    switch (op & 7u) {
    case 0: snprintf(o, cap, "%s st(0), st(%u)", ar[g], r); return;
    case 1:
        if (g == 0u) snprintf(o, cap, "fld st(%u)", r);
        else if (g == 1u) snprintf(o, cap, "fxch st(%u)", r);
        else if (g == 2u && r == 0u) snprintf(o, cap, "fnop");
        else if (g >= 4u && d9[low]) snprintf(o, cap, "%s", d9[low]);
        else d->bad = true;
        return;
    case 2: case 3: {
        static const char *const cm[4] = {"b", "e", "be", "u"};
        if (g < 4u) snprintf(o, cap, "fcmov%s%s st(0), st(%u)", (op & 1u) ? "n" : "", cm[g], r);
        else if (op == 0xDA && g == 5u && r == 1u) snprintf(o, cap, "fucompp");
        else if (op == 0xDB && g == 4u && r == 2u) snprintf(o, cap, "fnclex");
        else if (op == 0xDB && g == 4u && r == 3u) snprintf(o, cap, "fninit");
        else if (op == 0xDB && (g == 5u || g == 6u)) snprintf(o, cap, "%s st(0), st(%u)", g == 5u ? "fucomi" : "fcomi", r);
        else d->bad = true;
        return;
    }
    case 4: case 6: {
        static const char *const rv[8] = {"fadd", "fmul", NULL, NULL, "fsubr", "fsub", "fdivr", "fdiv"};
        if (op == 0xDE && g == 3u && r == 1u) snprintf(o, cap, "fcompp");
        else if (rv[g]) snprintf(o, cap, "%s%s st(%u), st(0)", rv[g], op == 0xDE ? "p" : "", r);
        else d->bad = true;
        return;
    }
    case 5: {
        static const char *const nm[8] = {"ffree", NULL, "fst", "fstp", "fucom", "fucomp", NULL, NULL};
        if (nm[g]) snprintf(o, cap, "%s st(%u)", nm[g], r);
        else d->bad = true;
        return;
    }
    default:
        if (g == 4u && r == 0u) snprintf(o, cap, "fnstsw ax");
        else if (g == 5u || g == 6u) snprintf(o, cap, "%s st(0), st(%u)", g == 5u ? "fucomip" : "fcomip", r);
        else d->bad = true;
        return;
    }
}

static const char *x64d_3dnow(uint8_t s) {
    static const struct { uint8_t c; const char *n; } k[] = {
        {0x0C, "pi2fw"}, {0x0D, "pi2fd"}, {0x1C, "pf2iw"}, {0x1D, "pf2id"}, {0x8A, "pfnacc"}, {0x8E, "pfpnacc"}, {0x90, "pfcmpge"},
        {0x94, "pfmin"}, {0x96, "pfrcp"}, {0x97, "pfrsqrt"}, {0x9A, "pfsub"}, {0x9E, "pfadd"}, {0xA0, "pfcmpgt"}, {0xA4, "pfmax"},
        {0xA6, "pfrcpit1"}, {0xA7, "pfrsqit1"}, {0xAA, "pfsubr"}, {0xAE, "pfacc"}, {0xB0, "pfcmpeq"}, {0xB4, "pfmul"}, {0xB6, "pfrcpit2"},
        {0xB7, "pmulhrw"}, {0xBB, "pswapd"}, {0xBF, "pavgusb"}};
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) if (k[i].c == s) return k[i].n;
    return NULL;
}

// 0F で始まる命令
static void x64d_0f(x64d_t *d, char *o, size_t cap) {
    char a[64], b[64];
    uint8_t op = x64d_u8(d);
    const uint8_t pfx = d->rep ? d->rep : d->op16 ? 0x66 : 0;
    const int sz = x64d_isz(d);
    unsigned map = 1;
    if (op == 0x38 || op == 0x3A) { map = (op == 0x38) ? 2 : 3; op = x64d_u8(d); }
    if (map == 2 && (op == 0xF0 || op == 0xF1)) { // CRC32 / MOVBE
        x64d_modrm(d);
        const int ms = (op == 0xF0) ? 1 : sz;
        if (d->rep == 0xF2) snprintf(o, cap, "crc32 %s, %s", x64d_gpr(a, d->reg, (d->rex & 8u) ? 8 : 4, true), x64d_rm(d, b, ms));
        else if (d->mem && op == 0xF0) snprintf(o, cap, "movbe %s, %s", x64d_gpr(a, d->reg, sz, true), x64d_mem(d, b, sz));
        else if (d->mem) snprintf(o, cap, "movbe %s, %s", x64d_mem(d, b, sz), x64d_gpr(a, d->reg, sz, true));
        else d->bad = true;
        return;
    }
    if (map == 3 && (op == 0x16 || op == 0x22) && pfx == 0x66) { // PEXTRD/Q・PINSRD/Q
        x64d_modrm(d);
        const unsigned im = x64d_u8(d);
        const bool q = (d->rex & 8u) != 0;
        if (op == 0x16) snprintf(o, cap, "pextr%c %s, xmm%u, %02Xh", q ? 'q' : 'd', x64d_rm(d, b, q ? 8 : 4), d->reg, im);
        else snprintf(o, cap, "pinsr%c xmm%u, %s, %02Xh", q ? 'q' : 'd', d->reg, x64d_rm(d, b, q ? 8 : 4), im);
        return;
    }
    if (map == 1) {
        switch (op) {
        case 0x05: snprintf(o, cap, "syscall"); return;
        case 0x06: snprintf(o, cap, "clts"); return;
        case 0x07: snprintf(o, cap, (d->rex & 8u) ? "sysretq" : "sysretd"); return;
        case 0x08: snprintf(o, cap, "invd"); return;
        case 0x09: snprintf(o, cap, "wbinvd"); return;
        case 0x0B: snprintf(o, cap, "ud2"); return;
        case 0x0E: snprintf(o, cap, "femms"); return;
        case 0x30: snprintf(o, cap, "wrmsr"); return;
        case 0x31: snprintf(o, cap, "rdtsc"); return;
        case 0x32: snprintf(o, cap, "rdmsr"); return;
        case 0x33: snprintf(o, cap, "rdpmc"); return;
        case 0x34: snprintf(o, cap, "sysenter"); return;
        case 0x35: snprintf(o, cap, (d->rex & 8u) ? "sysexitq" : "sysexitd"); return;
        case 0xA0: snprintf(o, cap, "push fs"); return;
        case 0xA1: snprintf(o, cap, "pop fs"); return;
        case 0xA2: snprintf(o, cap, "cpuid"); return;
        case 0xA8: snprintf(o, cap, "push gs"); return;
        case 0xA9: snprintf(o, cap, "pop gs"); return;
        case 0xAA: snprintf(o, cap, "rsm"); return;
        default: break;
        }
        if (op >= 0xC8 && op <= 0xCF) {
            snprintf(o, cap, "bswap %s", x64d_gpr(a, (op & 7u) | ((d->rex & 1u) << 3), sz, true));
            return;
        }
        if (op >= 0x80 && op <= 0x8F) {
            const uint32_t v = x64d_imm(d, 4);
            snprintf(o, cap, "j%s %08Xh", k_x64d_cc[op & 15u], (unsigned)(d->addr + d->i + v));
            return;
        }
        if (op >= 0x40 && op <= 0x4F) {
            x64d_modrm(d);
            snprintf(o, cap, "cmov%s %s, %s", k_x64d_cc[op & 15u], x64d_gpr(a, d->reg, sz, true), x64d_rm(d, b, sz));
            return;
        }
        if (op >= 0x90 && op <= 0x9F) {
            x64d_modrm(d);
            snprintf(o, cap, "set%s %s", k_x64d_cc[op & 15u], x64d_rm(d, b, 1));
            return;
        }
        if (op >= 0x71 && op <= 0x73) { // 即値のシフト
            static const char *const nm[3][8] = {{0, 0, "psrlw", 0, "psraw", 0, "psllw", 0}, {0, 0, "psrld", 0, "psrad", 0, "pslld", 0},
                                                 {0, 0, "psrlq", "psrldq", 0, 0, "psllq", "pslldq"}};
            x64d_modrm(d);
            const unsigned im = x64d_u8(d), g = d->reg & 7u;
            const char *m = nm[op - 0x71][g];
            if (d->mem || !m || (strlen(m) == 6 && !d->op16)) { d->bad = true; return; }
            snprintf(o, cap, "%s %smm%u, %02Xh", m, d->op16 ? "x" : "", d->op16 ? d->rm : (d->rm & 7u), im);
            return;
        }
        switch (op) {
        case 0x00: case 0x01: {
            static const char *const g0[8] = {"sldt", "str", "lldt", "ltr", "verr", "verw", NULL, NULL};
            static const char *const g1[8] = {"sgdt", "sidt", "lgdt", "lidt", "smsw", NULL, "lmsw", "invlpg"};
            x64d_modrm(d);
            const unsigned g = d->reg & 7u;
            if (op == 1 && !d->mem && (g < 4u || g == 7u)) {
                static const struct { uint8_t c; const char *n; } k[] = {
                    {0xC1, "vmcall"}, {0xC2, "vmlaunch"}, {0xC3, "vmresume"}, {0xC4, "vmxoff"}, {0xC8, "monitor"}, {0xC9, "mwait eax, ecx"},
                    {0xD8, "vmrun rax"}, {0xD9, "vmmcall"}, {0xDA, "vmload rax"}, {0xDB, "vmsave rax"}, {0xDC, "stgi"}, {0xDD, "clgi"},
                    {0xDE, "skinit eax"}, {0xDF, "invlpga rax, ecx"}, {0xF8, "swapgs"}, {0xF9, "rdtscp"}};
                const uint8_t c = (uint8_t)(0xC0u | (g << 3) | (d->rm & 7u));
                for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) if (k[i].c == c) { snprintf(o, cap, c == 0xC8 ? "%s %s, ecx, edx" : "%s", k[i].n, d->ia32 ? "eax" : "rax"); return; }
                d->bad = true;
                return;
            }
            const char *nm = op ? g1[g] : g0[g];
            if (!nm) { d->bad = true; return; }
            const int ms = (op == 1 && (g < 4u || g == 7u)) ? 0 : 2;
            snprintf(o, cap, "%s %s", nm, d->mem ? x64d_mem(d, b, ms) : x64d_gpr(b, d->rm, (g == 4u || g < 2u) ? sz : 2, true));
            return;
        }
        case 0x02: case 0x03:
            x64d_modrm(d);
            snprintf(o, cap, "%s %s, %s", op == 2 ? "lar" : "lsl", x64d_gpr(a, d->reg, sz, true), x64d_rm(d, b, d->mem ? 2 : sz));
            return;
        case 0x0D: case 0x18: {
            static const char *const pn[4] = {"prefetchnta", "prefetcht0", "prefetcht1", "prefetcht2"};
            x64d_modrm(d);
            const unsigned g = d->reg & 7u;
            if (!d->mem || (op == 0x18 && g > 3u)) { snprintf(o, cap, "nop %s", x64d_rm(d, b, sz)); return; }
            snprintf(o, cap, "%s %s", op == 0x18 ? pn[g] : (g == 1u) ? "prefetchw" : "prefetch", x64d_mem(d, b, 1));
            return;
        }
        case 0x0F: {
            x64d_modrm(d);
            const char *nm = x64d_3dnow(x64d_u8(d));
            if (!nm) { d->bad = true; return; }
            if (d->mem) x64d_mem(d, b, 8); else sprintf(b, "mm%u", d->rm & 7u);
            snprintf(o, cap, "%s mm%u, %s", nm, d->reg & 7u, b);
            return;
        }
        case 0x1E: case 0x1F:
            x64d_modrm(d);
            if (op == 0x1E && d->rep == 0xF3 && !d->mem && (d->reg & 7u) == 7u && (d->rm & 7u) == 2u) { snprintf(o, cap, "endbr64"); return; }
            snprintf(o, cap, "nop %s", x64d_rm(d, b, sz));
            return;
        case 0x20: case 0x21: case 0x22: case 0x23:
            x64d_modrm(d);
            d->mem = false;
            x64d_gpr(b, (d->p[d->i - 1u] & 7u) | ((d->rex & 1u) << 3), 8, true);
            sprintf(a, "%s%u", (op & 1u) ? "dr" : "cr", d->reg);
            snprintf(o, cap, "mov %s, %s", (op & 2u) ? a : b, (op & 2u) ? b : a);
            return;
        case 0x6E: case 0x7E:
            if (d->rep) break;
            x64d_modrm(d);
            sprintf(a, "%smm%u", d->op16 ? "x" : "", d->op16 ? d->reg : (d->reg & 7u));
            x64d_rm(d, b, (d->rex & 8u) ? 8 : 4);
            snprintf(o, cap, "mov%c %s, %s", (d->rex & 8u) ? 'q' : 'd', op == 0x6E ? a : b, op == 0x6E ? b : a);
            return;
        case 0xA3: case 0xAB: case 0xB3: case 0xBB: {
            static const char *const nm[4] = {"bt", "bts", "btr", "btc"};
            x64d_modrm(d);
            snprintf(o, cap, "%s %s, %s", nm[(op >> 3) & 3u], x64d_rm(d, b, sz), x64d_gpr(a, d->reg, sz, true));
            return;
        }
        case 0xA4: case 0xA5: case 0xAC: case 0xAD: {
            x64d_modrm(d);
            char im[8] = "cl";
            if (!(op & 1u)) sprintf(im, "%02Xh", x64d_u8(d));
            snprintf(o, cap, "%s %s, %s, %s", (op & 8u) ? "shrd" : "shld", x64d_rm(d, b, sz), x64d_gpr(a, d->reg, sz, true), im);
            return;
        }
        case 0xAE: {
            static const char *const nm[8] = {"fxsave", "fxrstor", "ldmxcsr", "stmxcsr", "xsave", "xrstor", "xsaveopt", "clflush"};
            x64d_modrm(d);
            const unsigned g = d->reg & 7u;
            if (!d->mem) {
                if (g < 5u) { d->bad = true; return; }
                snprintf(o, cap, g == 5u ? "lfence" : g == 6u ? "mfence" : "sfence");
                return;
            }
            snprintf(o, cap, "%s%s %s", nm[g], ((d->rex & 8u) && (g < 2u || (g > 3u && g < 7u))) ? "64" : "", x64d_mem(d, b, (g == 2u || g == 3u) ? 4 : g == 7u ? 1 : 0));
            return;
        }
        case 0xAF:
            x64d_modrm(d);
            snprintf(o, cap, "imul %s, %s", x64d_gpr(a, d->reg, sz, true), x64d_rm(d, b, sz));
            return;
        case 0xB0: case 0xB1: case 0xC0: case 0xC1: {
            const int s1 = (op & 1u) ? sz : 1;
            x64d_modrm(d);
            snprintf(o, cap, "%s %s, %s", op < 0xC0 ? "cmpxchg" : "xadd", x64d_rm(d, b, s1), x64d_gpr(a, d->reg, s1, d->rex != 0));
            return;
        }
        case 0xB2: case 0xB4: case 0xB5:
            x64d_modrm(d);
            if (!d->mem) { d->bad = true; return; }
            snprintf(o, cap, "%s %s, %s", op == 0xB2 ? "lss" : op == 0xB4 ? "lfs" : "lgs", x64d_gpr(a, d->reg, sz, true), x64d_mem(d, b, 0));
            return;
        case 0xB6: case 0xB7: case 0xBE: case 0xBF:
            x64d_modrm(d);
            snprintf(o, cap, "%s %s, %s", (op & 8u) ? "movsx" : "movzx", x64d_gpr(a, d->reg, sz, true), x64d_rm(d, b, (op & 1u) ? 2 : 1));
            return;
        case 0xB8: case 0xBC: case 0xBD:
            if (op == 0xB8 && d->rep != 0xF3) { d->bad = true; return; }
            x64d_modrm(d);
            snprintf(o, cap, "%s %s, %s", op == 0xB8 ? "popcnt" : op == 0xBC ? (d->rep == 0xF3 ? "tzcnt" : "bsf") : (d->rep == 0xF3 ? "lzcnt" : "bsr"),
                     x64d_gpr(a, d->reg, sz, true), x64d_rm(d, b, sz));
            return;
        case 0xBA: {
            static const char *const nm[4] = {"bt", "bts", "btr", "btc"};
            x64d_modrm(d);
            const unsigned im = x64d_u8(d);
            if ((d->reg & 7u) < 4u) { d->bad = true; return; }
            snprintf(o, cap, "%s %s, %02Xh", nm[d->reg & 3u], x64d_rm(d, b, sz), im);
            return;
        }
        case 0xC2: {
            static const char *const cn[8] = {"eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord"};
            const char *sf = pfx == 0x66 ? "pd" : pfx == 0xF3 ? "ss" : pfx == 0xF2 ? "sd" : "ps";
            x64d_modrm(d);
            const unsigned im = x64d_u8(d);
            if (d->mem) x64d_mem(d, b, pfx == 0xF3 ? 4 : pfx == 0xF2 ? 8 : 16); else sprintf(b, "xmm%u", d->rm);
            if (im < 8u) snprintf(o, cap, "cmp%s%s xmm%u, %s", cn[im], sf, d->reg, b);
            else snprintf(o, cap, "cmp%s xmm%u, %s, %02Xh", sf, d->reg, b, im);
            return;
        }
        case 0xC7:
            x64d_modrm(d);
            if (!d->mem || (d->reg & 7u) != 1u) { d->bad = true; return; }
            if (d->rex & 8u) snprintf(o, cap, "cmpxchg16b %s", x64d_mem(d, b, 16));
            else snprintf(o, cap, "cmpxchg8b %s", x64d_mem(d, b, 8));
            return;
        default: break;
        }
        if ((op == 0x12 || op == 0x16) && !pfx && d->i < d->n && d->p[d->i] >= 0xC0u) { // レジスタ同士は別の名前
            x64d_modrm(d);
            snprintf(o, cap, "%s xmm%u, xmm%u", op == 0x12 ? "movhlps" : "movlhps", d->reg, d->rm);
            return;
        }
    }
    const uint16_t key = (uint16_t)((map << 8) | op);
    for (size_t k = 0; k < sizeof k_x64d / sizeof k_x64d[0]; k++) {
        if (k_x64d[k].op != key || k_x64d[k].pfx != pfx) continue;
        if (k_x64d[k].fmt[0]) x64d_modrm(d);
        x64d_args(d, o, cap, k_x64d[k].name, k_x64d[k].fmt);
        return;
    }
    d->bad = true;
}

static void x64d_one(x64d_t *d, char *o, size_t cap) {
    static const char *const al[8] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"};
    static const char *const sh[8] = {"rol", "ror", "rcl", "rcr", "shl", "shr", "shl", "sar"};
    static const char *const sfx[4] = {"b", "w", "d", "q"};
    char a[64], b[64];
    uint8_t op = 0;
    for (;;) {
        op = x64d_u8(d);
        if (d->bad || d->i > 15u) { d->bad = true; return; }
        if (op == 0x66) d->op16 = true;
        else if (op == 0x67) d->a32 = true;
        else if (op == 0xF2 || op == 0xF3) d->rep = op;
        else if (op == 0xF0) d->lock = true;
        else if (op == 0x64 || op == 0x65) d->seg = (uint8_t)(op - 0x64 + 5);
        else if (op == 0x26 || op == 0x2E || op == 0x36 || op == 0x3E) continue; // ロングモードでは効かない
        else break;
    }
    if ((op & 0xF0u) == 0x40u) { d->rex = op; op = x64d_u8(d); }
    const int sz = x64d_isz(d), s1 = (op & 1u) ? sz : 1;
    const unsigned rb = (op & 7u) | ((d->rex & 1u) << 3);
    const int iz = (sz == 2) ? 2 : 4;
    const bool rx = (d->rex != 0);
    if (op == 0x0F) { x64d_0f(d, o, cap); return; }
    if (op < 0x40 && (op & 7u) < 6u) {
        const char *nm = al[op >> 3];
        if ((op & 7u) >= 4u) {
            const uint32_t v = x64d_imm(d, s1 == 1 ? 1 : iz);
            snprintf(o, cap, "%s %s, %0*Xh", nm, x64d_gpr(a, 0, s1, rx), s1 == 1 ? 2 : iz * 2, (unsigned)v);
            return;
        }
        x64d_modrm(d);
        x64d_rm(d, b, s1);
        x64d_gpr(a, d->reg, s1, rx);
        snprintf(o, cap, "%s %s, %s", nm, (op & 2u) ? a : b, (op & 2u) ? b : a);
        return;
    }
    if (op >= 0x50 && op <= 0x5F) {
        snprintf(o, cap, "%s %s", op < 0x58 ? "push" : "pop", x64d_gpr(a, rb, d->op16 ? 2 : 8, true));
        return;
    }
    if (op >= 0x70 && op <= 0x7F) {
        const int8_t v = (int8_t)x64d_u8(d);
        snprintf(o, cap, "j%s %08Xh", k_x64d_cc[op & 15u], (unsigned)(d->addr + d->i + (uint32_t)(int32_t)v));
        return;
    }
    if (op >= 0xB0 && op <= 0xB7) { snprintf(o, cap, "mov %s, %02Xh", x64d_gpr(a, rb, 1, rx), x64d_u8(d)); return; }
    if (op >= 0xB8 && op <= 0xBF) {
        const uint32_t lo = x64d_imm(d, sz == 2 ? 2 : 4);
        if (sz == 8) {
            const uint32_t hi = x64d_imm(d, 4);
            snprintf(o, cap, "mov %s, %08X%08Xh", x64d_gpr(a, rb, 8, true), (unsigned)hi, (unsigned)lo);
        } else {
            snprintf(o, cap, "mov %s, %0*Xh", x64d_gpr(a, rb, sz, true), sz * 2, (unsigned)lo);
        }
        return;
    }
    if (op >= 0xD8 && op <= 0xDF) { x64d_x87(d, op, o, cap); return; }
    if (op >= 0x91 && op <= 0x97) { snprintf(o, cap, "xchg %s, %s", x64d_gpr(b, rb, sz, true), x64d_gpr(a, 0, sz, true)); return; }
    switch (op) {
    case 0x63:
        x64d_modrm(d);
        snprintf(o, cap, "movsxd %s, %s", x64d_gpr(a, d->reg, sz, true), x64d_rm(d, b, 4));
        return;
    case 0x68: snprintf(o, cap, "push %08Xh", (unsigned)x64d_imm(d, 4)); return;
    case 0x6A: snprintf(o, cap, "push %02Xh", x64d_u8(d)); return;
    case 0x69: case 0x6B: {
        x64d_modrm(d);
        const int k = (op == 0x6B) ? 1 : iz;
        const uint32_t v = x64d_imm(d, k);
        snprintf(o, cap, "imul %s, %s, %0*Xh", x64d_gpr(a, d->reg, sz, true), x64d_rm(d, b, sz), k * 2, (unsigned)v);
        return;
    }
    case 0x80: case 0x81: case 0x83: {
        x64d_modrm(d);
        const int k = (op == 0x81) ? iz : 1;
        const uint32_t v = x64d_imm(d, k);
        snprintf(o, cap, "%s%s %s, %0*Xh", d->lock ? "lock " : "", al[d->reg & 7u], x64d_rm(d, b, s1), k * 2, (unsigned)v);
        return;
    }
    case 0x84: case 0x85: case 0x86: case 0x87: case 0x88: case 0x89:
        x64d_modrm(d);
        snprintf(o, cap, "%s %s, %s", op < 0x86 ? "test" : op < 0x88 ? "xchg" : "mov", x64d_rm(d, b, s1), x64d_gpr(a, d->reg, s1, rx));
        return;
    case 0x8A: case 0x8B:
        x64d_modrm(d);
        snprintf(o, cap, "mov %s, %s", x64d_gpr(a, d->reg, s1, rx), x64d_rm(d, b, s1));
        return;
    case 0x8C: case 0x8E: {
        static const char *const sg[8] = {"es", "cs", "ss", "ds", "fs", "gs", "?", "?"};
        x64d_modrm(d);
        x64d_rm(d, b, d->mem ? 2 : (op == 0x8E) ? 4 : sz);
        snprintf(o, cap, "mov %s, %s", op == 0x8C ? b : sg[d->reg & 7u], op == 0x8C ? sg[d->reg & 7u] : b);
        return;
    }
    case 0x8D:
        x64d_modrm(d);
        if (!d->mem) { d->bad = true; return; }
        snprintf(o, cap, "lea %s, %s", x64d_gpr(a, d->reg, sz, true), x64d_mem(d, b, 0));
        return;
    case 0x8F: case 0xC6: case 0xC7: {
        x64d_modrm(d);
        if ((d->reg & 7u) != 0u) { d->bad = true; return; }
        if (op == 0x8F) { snprintf(o, cap, "pop %s", x64d_rm(d, b, 8)); return; }
        const int k = (op == 0xC6) ? 1 : iz;
        const uint32_t v = x64d_imm(d, k);
        snprintf(o, cap, "mov %s, %0*Xh", x64d_rm(d, b, s1), k * 2, (unsigned)v);
        return;
    }
    case 0x90:
        if (d->rex & 1u) snprintf(o, cap, "xchg %s, %s", x64d_gpr(b, 8, sz, true), x64d_gpr(a, 0, sz, true));
        else snprintf(o, cap, d->rep == 0xF3 ? "pause" : "nop");
        return;
    case 0x98: snprintf(o, cap, sz == 8 ? "cdqe" : sz == 2 ? "cbw" : "cwde"); return;
    case 0x99: snprintf(o, cap, sz == 8 ? "cqo" : sz == 2 ? "cwd" : "cdq"); return;
    case 0x9B: snprintf(o, cap, "fwait"); return;
    case 0x9C: snprintf(o, cap, "pushfq"); return;
    case 0x9D: snprintf(o, cap, "popfq"); return;
    case 0x9E: snprintf(o, cap, "sahf"); return;
    case 0x9F: snprintf(o, cap, "lahf"); return;
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: {
        const uint32_t lo = x64d_imm(d, 4), hi = d->a32 ? 0u : x64d_imm(d, 4);
        x64d_gpr(a, 0, s1, rx);
        sprintf(b, "[%08X%08Xh]", (unsigned)hi, (unsigned)lo);
        snprintf(o, cap, "movabs %s, %s", (op & 2u) ? b : a, (op & 2u) ? a : b);
        return;
    }
    case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF: {
        const char *nm = op < 0xA6 ? "movs" : op < 0xA8 ? "cmps" : op < 0xAC ? "stos" : op < 0xAE ? "lods" : "scas";
        const char *rp = "";
        if (d->rep) rp = (op == 0xA6 || op == 0xA7 || op >= 0xAE) ? (d->rep == 0xF3 ? "repe " : "repne ") : "rep ";
        snprintf(o, cap, "%s%s%s", rp, nm, sfx[s1 == 1 ? 0 : s1 == 2 ? 1 : s1 == 4 ? 2 : 3]);
        return;
    }
    case 0x6C: case 0x6D: case 0x6E: case 0x6F:
        snprintf(o, cap, "%s%s%s", d->rep ? "rep " : "", op < 0x6E ? "ins" : "outs", (op & 1u) ? (d->op16 ? "w" : "d") : "b");
        return;
    case 0xA8: case 0xA9: {
        const uint32_t v = x64d_imm(d, s1 == 1 ? 1 : iz);
        snprintf(o, cap, "test %s, %0*Xh", x64d_gpr(a, 0, s1, rx), s1 == 1 ? 2 : iz * 2, (unsigned)v);
        return;
    }
    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
        x64d_modrm(d);
        char im[8] = "1";
        if (op < 0xD0) sprintf(im, "%02Xh", x64d_u8(d));
        else if (op >= 0xD2) strcpy(im, "cl");
        snprintf(o, cap, "%s %s, %s", sh[d->reg & 7u], x64d_rm(d, b, s1), im);
        return;
    }
    case 0xC2: snprintf(o, cap, "ret %04Xh", (unsigned)x64d_imm(d, 2)); return;
    case 0xC3: snprintf(o, cap, "%sret", d->rep == 0xF3 ? "repz " : ""); return;
    case 0xC8: {
        const unsigned v = x64d_imm(d, 2), l = x64d_u8(d);
        snprintf(o, cap, "enter %04Xh, %02Xh", v, l);
        return;
    }
    case 0xC9: snprintf(o, cap, "leave"); return;
    case 0xCA: snprintf(o, cap, "retf %04Xh", (unsigned)x64d_imm(d, 2)); return;
    case 0xCB: snprintf(o, cap, "retf"); return;
    case 0xCC: snprintf(o, cap, "int3"); return;
    case 0xCD: snprintf(o, cap, "int %02Xh", x64d_u8(d)); return;
    case 0xCF: snprintf(o, cap, sz == 8 ? "iretq" : sz == 2 ? "iretw" : "iretd"); return;
    case 0xD7: snprintf(o, cap, "xlatb"); return;
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: {
        static const char *const nm[4] = {"loopne", "loope", "loop", "jrcxz"};
        const int8_t v = (int8_t)x64d_u8(d);
        snprintf(o, cap, "%s %08Xh", (op == 0xE3 && d->a32) ? "jecxz" : nm[op & 3u], (unsigned)(d->addr + d->i + (uint32_t)(int32_t)v));
        return;
    }
    case 0xE4: case 0xE5: snprintf(o, cap, "in %s, %02Xh", op & 1u ? (d->op16 ? "ax" : "eax") : "al", x64d_u8(d)); return;
    case 0xE6: case 0xE7: snprintf(o, cap, "out %02Xh, %s", x64d_u8(d), op & 1u ? (d->op16 ? "ax" : "eax") : "al"); return;
    case 0xEC: case 0xED: snprintf(o, cap, "in %s, dx", op & 1u ? (d->op16 ? "ax" : "eax") : "al"); return;
    case 0xEE: case 0xEF: snprintf(o, cap, "out dx, %s", op & 1u ? (d->op16 ? "ax" : "eax") : "al"); return;
    case 0xE8: case 0xE9: case 0xEB: {
        const int32_t v = (op == 0xEB) ? (int8_t)x64d_u8(d) : (int32_t)x64d_imm(d, 4);
        snprintf(o, cap, "%s %08Xh", op == 0xE8 ? "call" : "jmp", (unsigned)(d->addr + d->i + (uint32_t)v));
        return;
    }
    case 0xF4: snprintf(o, cap, "hlt"); return;
    case 0xF5: snprintf(o, cap, "cmc"); return;
    case 0xF8: snprintf(o, cap, "clc"); return;
    case 0xF9: snprintf(o, cap, "stc"); return;
    case 0xFA: snprintf(o, cap, "cli"); return;
    case 0xFB: snprintf(o, cap, "sti"); return;
    case 0xFC: snprintf(o, cap, "cld"); return;
    case 0xFD: snprintf(o, cap, "std"); return;
    case 0xF6: case 0xF7: {
        static const char *const nm[8] = {"test", "test", "not", "neg", "mul", "imul", "div", "idiv"};
        x64d_modrm(d);
        const unsigned g = d->reg & 7u;
        if (g < 2u) {
            const int k = (op == 0xF6) ? 1 : iz;
            const uint32_t v = x64d_imm(d, k);
            snprintf(o, cap, "test %s, %0*Xh", x64d_rm(d, b, s1), k * 2, (unsigned)v);
            return;
        }
        snprintf(o, cap, "%s %s", nm[g], x64d_rm(d, b, s1));
        return;
    }
    case 0xFE: case 0xFF: {
        static const char *const nm[8] = {"inc", "dec", "call", "call far", "jmp", "jmp far", "push", NULL};
        x64d_modrm(d);
        const unsigned g = d->reg & 7u;
        if (!nm[g] || (op == 0xFE && g > 1u) || ((g == 3u || g == 5u) && !d->mem)) { d->bad = true; return; }
        snprintf(o, cap, "%s %s", nm[g], x64d_rm(d, b, g < 2u ? s1 : (g == 3u || g == 5u) ? 0 : 8));
        return;
    }
    default: d->bad = true; return;
    }
}

static bool dec_x64(const uint8_t *p, uint32_t n, uint32_t addr, fdis_insn_t *out) {
    x64d_t d;
    memset(&d, 0, sizeof d);
    d.p = p;
    d.n = n;
    d.addr = addr;
    char t[160] = "";
    x64d_one(&d, t, sizeof t);
    if (d.bad || d.i == 0u || d.i > 15u || t[0] == '\0') return false;
    out->len = (uint8_t)d.i;
    snprintf(out->text, sizeof out->text, "%s%.50s", (d.lock && strncmp(t, "lock ", 5) != 0) ? "lock " : "", t);
    return true;
}

// 32 ビットのコードで、i386 の版が知らない SSE2 以降の命令を読む。
// first = true は i386 の版より前に呼ぶときで、66・F2・F3 が命令の一部になる形だけを引き受ける
static bool dec_ia32_simd(const uint8_t *p, uint32_t n, uint32_t addr, fdis_insn_t *out, bool first) {
    x64d_t d;
    memset(&d, 0, sizeof d);
    d.p = p;
    d.n = n;
    d.addr = addr;
    d.a32 = d.ia32 = true;
    for (;;) {
        const uint8_t c = x64d_u8(&d);
        if (d.bad || d.i > 5u) return false;
        if (c == 0x0F) break;
        if (c == 0x66) d.op16 = true;
        else if (c == 0xF2 || c == 0xF3) d.rep = c;
        else if (c == 0x64 || c == 0x65) d.seg = (uint8_t)(c - 0x64 + 5);
        else if (c == 0x26 || c == 0x2E || c == 0x36 || c == 0x3E) d.seg = (uint8_t)(((c >> 3) & 3u) + 1u);
        else return false;
    }
    if (d.i >= n) return false;
    if (first) {
        const uint8_t op = p[d.i], pfx = d.rep ? d.rep : d.op16 ? 0x66 : 0;
        const unsigned map = (op == 0x38) ? 2u : (op == 0x3A) ? 3u : 1u;
        if (!pfx || (map > 1u && d.i + 1u >= n)) return false;
        const uint16_t key = (uint16_t)((map << 8) | (map > 1u ? p[d.i + 1u] : op));
        bool hit = (pfx == 0x66 && ((op >= 0x71 && op <= 0x73) || op == 0xC2)) || (pfx == 0xF2 && op == 0xC2);
        for (size_t k = 0; k < sizeof k_x64d / sizeof k_x64d[0] && !hit; k++)
            hit = (k_x64d[k].op == key && k_x64d[k].pfx == pfx);
        if (!hit) return false;
    }
    char t[160] = "";
    x64d_0f(&d, t, sizeof t);
    if (d.bad || d.i > 15u || t[0] == '\0') return false;
    out->len = (uint8_t)d.i;
    snprintf(out->text, sizeof out->text, "%.55s", t);
    return true;
}
