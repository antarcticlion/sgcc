// x86_simd.inc — SIMD の組み込み関数（__builtin_ia32_*）と命令の対応。x86-64 と、SSE2 のある ia32 で共用する
// MIT License
// op は 0x0Fxx・0x38xx（0F 38 xx）・0x3Axx（0F 3A xx）。w は REX.W の付く 64 ビット専用の形
typedef enum {
    K_XX,   // xmm = op(xmm, xmm)
    K_XXI,  // xmm = op(xmm, xmm, 即値)
    K_X,    // xmm = op(xmm)
    K_XI,   // xmm = op(xmm, 即値)
    K_XSH,  // xmm = op(xmm, 整数の数)
    K_XSB,  // xmm = バイト単位のシフト（即値。sub が /n）
    K_IX,   // 整数 = op(xmm)
    K_XXR,  // xmm = op(xmm, 整数)
    K_COMI, // 比較（sub が条件）
    K_ST,   // op [番地], xmm
    K_STI,  // op [番地], 整数
    K_P,    // op [番地]（sub が /n）
    K_MM,   // mm = op(mm, mm)
    K_MSH,  // mm = op(mm, 整数の数)
    K_3D2,  // 3DNow!: mm = op(mm, mm)
    K_3D1,  // 3DNow!: mm = op(mm)
    K_ZERO, // 引数のない命令
    K_R,    // 整数 = op(整数)
    K_M1,   // mm = op(mm)
    K_BLND, // xmm = op(xmm, xmm, 選ぶ面)。面は XMM0 に置く
    K_TEST, // PTEST（sub が条件）
    K_PXR,  // 整数 = op(xmm, 即値)（取り出し）
    K_PIN,  // xmm = op(xmm, 整数, 即値)（差し込み）
    K_CRC,  // 整数 = CRC32(整数, 整数)（sub が右の大きさ）
    K_STR,  // PCMPISTRI / M（sub が条件。0xFE = 番号、0xFF = 面）
    K_STRL, // PCMPESTRI / M（長さつき）
    K_MISC  // 個別に扱う（sub が番号）
} x64_simd_kind_t;
typedef struct {
    const char *name;
    uint8_t kind, pfx;
    uint16_t op;
    uint8_t sub, w;
    uint16_t feat;
} x64_simd_t;
enum { MI_MOVD_TO, MI_MOVD_FROM, MI_PMOVMSKB, MI_PSHUFW, MI_PEXTRW, MI_PINSRW, MI_MOVNTQ, MI_MASKMOVQ,
       MI_PREFETCH, MI_PEXTRW128, MI_PINSRW128, MI_MASKMOVDQU, MI_EXTRQI, MI_INSERTQI, MI_MONITOR,
       MI_MWAIT, MI_PALIGNR, MI_CX16 };
#define M3 SGCC_X64_SSE3
#define M4 SGCC_X64_SSE4A
#define MP SGCC_X64_POPCNT
#define ML SGCC_X64_LZCNT
#define S3 SGCC_X64_SSSE3
#define S1 SGCC_X64_SSE41
#define S2 SGCC_X64_SSE42
#define AE SGCC_X64_AES
#define DN SGCC_X64_3DNOW
static const x64_simd_t k_x64_simd[] = {
    // SSE（単精度）
    {"addps", K_XX, 0, 0x0F58, 0, 0, 0}, {"subps", K_XX, 0, 0x0F5C, 0, 0, 0},
    {"mulps", K_XX, 0, 0x0F59, 0, 0, 0}, {"divps", K_XX, 0, 0x0F5E, 0, 0, 0},
    {"minps", K_XX, 0, 0x0F5D, 0, 0, 0}, {"maxps", K_XX, 0, 0x0F5F, 0, 0, 0},
    {"andps", K_XX, 0, 0x0F54, 0, 0, 0}, {"andnps", K_XX, 0, 0x0F55, 0, 0, 0},
    {"orps", K_XX, 0, 0x0F56, 0, 0, 0}, {"xorps", K_XX, 0, 0x0F57, 0, 0, 0},
    {"unpcklps", K_XX, 0, 0x0F14, 0, 0, 0}, {"unpckhps", K_XX, 0, 0x0F15, 0, 0, 0},
    {"addss", K_XX, 0xF3, 0x0F58, 0, 0, 0}, {"subss", K_XX, 0xF3, 0x0F5C, 0, 0, 0},
    {"mulss", K_XX, 0xF3, 0x0F59, 0, 0, 0}, {"divss", K_XX, 0xF3, 0x0F5E, 0, 0, 0},
    {"minss", K_XX, 0xF3, 0x0F5D, 0, 0, 0}, {"maxss", K_XX, 0xF3, 0x0F5F, 0, 0, 0},
    {"sqrtps", K_X, 0, 0x0F51, 0, 0, 0}, {"rsqrtps", K_X, 0, 0x0F52, 0, 0, 0},
    {"rcpps", K_X, 0, 0x0F53, 0, 0, 0}, {"sqrtss", K_X, 0xF3, 0x0F51, 0, 0, 0},
    {"shufps", K_XXI, 0, 0x0FC6, 0, 0, 0}, {"cmpps", K_XXI, 0, 0x0FC2, 0, 0, 0},
    {"movmskps", K_IX, 0, 0x0F50, 0, 0, 0}, {"cvttss2si", K_IX, 0xF3, 0x0F2C, 0, 0, 0},
    {"cvtss2si", K_IX, 0xF3, 0x0F2D, 0, 0, 0}, {"cvtss2si64", K_IX, 0xF3, 0x0F2D, 0, 1, 0},
    {"cvttss2si64", K_IX, 0xF3, 0x0F2C, 0, 1, 0},
    {"cvtsi2ss", K_XXR, 0xF3, 0x0F2A, 0, 0, 0}, {"cvtsi642ss", K_XXR, 0xF3, 0x0F2A, 0, 1, 0},
    {"comieq_ss", K_COMI, 0, 0x0F2F, CC_E, 0, 0}, {"comilt_ss", K_COMI, 0, 0x0F2F, CC_B, 0, 0},
    {"comile_ss", K_COMI, 0, 0x0F2F, CC_BE, 0, 0}, {"comigt_ss", K_COMI, 0, 0x0F2F, CC_A, 0, 0},
    {"comige_ss", K_COMI, 0, 0x0F2F, CC_AE, 0, 0}, {"movntps", K_ST, 0, 0x0F2B, 0, 0, 0},
    {"cmpss", K_XXI, 0xF3, 0x0FC2, 0, 0, 0}, {"comineq_ss", K_COMI, 0, 0x0F2F, CC_NE, 0, 0},
    {"rcpss", K_X, 0xF3, 0x0F53, 0, 0, 0}, {"rsqrtss", K_X, 0xF3, 0x0F52, 0, 0, 0},
    // SSE2（倍精度）
    {"addpd", K_XX, 0x66, 0x0F58, 0, 0, 0}, {"subpd", K_XX, 0x66, 0x0F5C, 0, 0, 0},
    {"mulpd", K_XX, 0x66, 0x0F59, 0, 0, 0}, {"divpd", K_XX, 0x66, 0x0F5E, 0, 0, 0},
    {"minpd", K_XX, 0x66, 0x0F5D, 0, 0, 0}, {"maxpd", K_XX, 0x66, 0x0F5F, 0, 0, 0},
    {"andpd", K_XX, 0x66, 0x0F54, 0, 0, 0}, {"andnpd", K_XX, 0x66, 0x0F55, 0, 0, 0},
    {"orpd", K_XX, 0x66, 0x0F56, 0, 0, 0}, {"xorpd", K_XX, 0x66, 0x0F57, 0, 0, 0},
    {"unpcklpd", K_XX, 0x66, 0x0F14, 0, 0, 0}, {"unpckhpd", K_XX, 0x66, 0x0F15, 0, 0, 0},
    {"addsd", K_XX, 0xF2, 0x0F58, 0, 0, 0}, {"subsd", K_XX, 0xF2, 0x0F5C, 0, 0, 0},
    {"mulsd", K_XX, 0xF2, 0x0F59, 0, 0, 0}, {"divsd", K_XX, 0xF2, 0x0F5E, 0, 0, 0},
    {"minsd", K_XX, 0xF2, 0x0F5D, 0, 0, 0}, {"maxsd", K_XX, 0xF2, 0x0F5F, 0, 0, 0},
    {"sqrtpd", K_X, 0x66, 0x0F51, 0, 0, 0}, {"sqrtsd", K_XX, 0xF2, 0x0F51, 0, 0, 0},
    {"shufpd", K_XXI, 0x66, 0x0FC6, 0, 0, 0}, {"cmppd", K_XXI, 0x66, 0x0FC2, 0, 0, 0},
    {"cmpsd", K_XXI, 0xF2, 0x0FC2, 0, 0, 0}, {"movmskpd", K_IX, 0x66, 0x0F50, 0, 0, 0},
    {"comieq_sd", K_COMI, 0x66, 0x0F2F, CC_E, 0, 0}, {"comilt_sd", K_COMI, 0x66, 0x0F2F, CC_B, 0, 0},
    {"comile_sd", K_COMI, 0x66, 0x0F2F, CC_BE, 0, 0}, {"comigt_sd", K_COMI, 0x66, 0x0F2F, CC_A, 0, 0},
    {"comige_sd", K_COMI, 0x66, 0x0F2F, CC_AE, 0, 0}, {"comineq_sd", K_COMI, 0x66, 0x0F2F, CC_NE, 0, 0},
    {"cvtps2pd", K_X, 0, 0x0F5A, 0, 0, 0}, {"cvtpd2ps", K_X, 0x66, 0x0F5A, 0, 0, 0},
    {"cvtdq2ps", K_X, 0, 0x0F5B, 0, 0, 0}, {"cvtps2dq", K_X, 0x66, 0x0F5B, 0, 0, 0},
    {"cvttps2dq", K_X, 0xF3, 0x0F5B, 0, 0, 0}, {"cvtdq2pd", K_X, 0xF3, 0x0FE6, 0, 0, 0},
    {"cvtpd2dq", K_X, 0xF2, 0x0FE6, 0, 0, 0}, {"cvttpd2dq", K_X, 0x66, 0x0FE6, 0, 0, 0},
    {"cvtss2sd", K_XX, 0xF3, 0x0F5A, 0, 0, 0}, {"cvtsd2ss", K_XX, 0xF2, 0x0F5A, 0, 0, 0},
    {"cvtsd2si", K_IX, 0xF2, 0x0F2D, 0, 0, 0}, {"cvtsd2si64", K_IX, 0xF2, 0x0F2D, 0, 1, 0},
    {"cvttsd2si", K_IX, 0xF2, 0x0F2C, 0, 0, 0}, {"cvttsd2si64", K_IX, 0xF2, 0x0F2C, 0, 1, 0},
    {"cvtsi2sd", K_XXR, 0xF2, 0x0F2A, 0, 0, 0}, {"cvtsi642sd", K_XXR, 0xF2, 0x0F2A, 0, 1, 0},
    {"movntpd", K_ST, 0x66, 0x0F2B, 0, 0, 0}, {"movntdq", K_ST, 0x66, 0x0FE7, 0, 0, 0},
    {"movnti", K_STI, 0, 0x0FC3, 0, 0, 0}, {"movnti64", K_STI, 0, 0x0FC3, 0, 1, 0},
    // SSE2（整数 128 ビット）
    {"paddb128", K_XX, 0x66, 0x0FFC, 0, 0, 0}, {"paddw128", K_XX, 0x66, 0x0FFD, 0, 0, 0},
    {"paddd128", K_XX, 0x66, 0x0FFE, 0, 0, 0}, {"paddq128", K_XX, 0x66, 0x0FD4, 0, 0, 0},
    {"paddsb128", K_XX, 0x66, 0x0FEC, 0, 0, 0}, {"paddsw128", K_XX, 0x66, 0x0FED, 0, 0, 0},
    {"paddusb128", K_XX, 0x66, 0x0FDC, 0, 0, 0}, {"paddusw128", K_XX, 0x66, 0x0FDD, 0, 0, 0},
    {"psubb128", K_XX, 0x66, 0x0FF8, 0, 0, 0}, {"psubw128", K_XX, 0x66, 0x0FF9, 0, 0, 0},
    {"psubd128", K_XX, 0x66, 0x0FFA, 0, 0, 0}, {"psubq128", K_XX, 0x66, 0x0FFB, 0, 0, 0},
    {"psubsb128", K_XX, 0x66, 0x0FE8, 0, 0, 0}, {"psubsw128", K_XX, 0x66, 0x0FE9, 0, 0, 0},
    {"psubusb128", K_XX, 0x66, 0x0FD8, 0, 0, 0}, {"psubusw128", K_XX, 0x66, 0x0FD9, 0, 0, 0},
    {"pmullw128", K_XX, 0x66, 0x0FD5, 0, 0, 0}, {"pmulhw128", K_XX, 0x66, 0x0FE5, 0, 0, 0},
    {"pmulhuw128", K_XX, 0x66, 0x0FE4, 0, 0, 0}, {"pmuludq128", K_XX, 0x66, 0x0FF4, 0, 0, 0},
    {"pmaddwd128", K_XX, 0x66, 0x0FF5, 0, 0, 0}, {"psadbw128", K_XX, 0x66, 0x0FF6, 0, 0, 0},
    {"pavgb128", K_XX, 0x66, 0x0FE0, 0, 0, 0}, {"pavgw128", K_XX, 0x66, 0x0FE3, 0, 0, 0},
    {"pmaxub128", K_XX, 0x66, 0x0FDE, 0, 0, 0}, {"pminub128", K_XX, 0x66, 0x0FDA, 0, 0, 0},
    {"pmaxsw128", K_XX, 0x66, 0x0FEE, 0, 0, 0}, {"pminsw128", K_XX, 0x66, 0x0FEA, 0, 0, 0},
    {"pand128", K_XX, 0x66, 0x0FDB, 0, 0, 0}, {"pandn128", K_XX, 0x66, 0x0FDF, 0, 0, 0},
    {"por128", K_XX, 0x66, 0x0FEB, 0, 0, 0}, {"pxor128", K_XX, 0x66, 0x0FEF, 0, 0, 0},
    {"pcmpeqb128", K_XX, 0x66, 0x0F74, 0, 0, 0}, {"pcmpeqw128", K_XX, 0x66, 0x0F75, 0, 0, 0},
    {"pcmpeqd128", K_XX, 0x66, 0x0F76, 0, 0, 0}, {"pcmpgtb128", K_XX, 0x66, 0x0F64, 0, 0, 0},
    {"pcmpgtw128", K_XX, 0x66, 0x0F65, 0, 0, 0}, {"pcmpgtd128", K_XX, 0x66, 0x0F66, 0, 0, 0},
    {"packsswb128", K_XX, 0x66, 0x0F63, 0, 0, 0}, {"packssdw128", K_XX, 0x66, 0x0F6B, 0, 0, 0},
    {"packuswb128", K_XX, 0x66, 0x0F67, 0, 0, 0},
    {"punpckhbw128", K_XX, 0x66, 0x0F68, 0, 0, 0}, {"punpckhwd128", K_XX, 0x66, 0x0F69, 0, 0, 0},
    {"punpckhdq128", K_XX, 0x66, 0x0F6A, 0, 0, 0}, {"punpckhqdq128", K_XX, 0x66, 0x0F6D, 0, 0, 0},
    {"punpcklbw128", K_XX, 0x66, 0x0F60, 0, 0, 0}, {"punpcklwd128", K_XX, 0x66, 0x0F61, 0, 0, 0},
    {"punpckldq128", K_XX, 0x66, 0x0F62, 0, 0, 0}, {"punpcklqdq128", K_XX, 0x66, 0x0F6C, 0, 0, 0},
    {"psllw128", K_XX, 0x66, 0x0FF1, 0, 0, 0}, {"pslld128", K_XX, 0x66, 0x0FF2, 0, 0, 0},
    {"psllq128", K_XX, 0x66, 0x0FF3, 0, 0, 0}, {"psrlw128", K_XX, 0x66, 0x0FD1, 0, 0, 0},
    {"psrld128", K_XX, 0x66, 0x0FD2, 0, 0, 0}, {"psrlq128", K_XX, 0x66, 0x0FD3, 0, 0, 0},
    {"psraw128", K_XX, 0x66, 0x0FE1, 0, 0, 0}, {"psrad128", K_XX, 0x66, 0x0FE2, 0, 0, 0},
    {"psllwi128", K_XSH, 0x66, 0x0FF1, 0, 0, 0}, {"pslldi128", K_XSH, 0x66, 0x0FF2, 0, 0, 0},
    {"psllqi128", K_XSH, 0x66, 0x0FF3, 0, 0, 0}, {"psrlwi128", K_XSH, 0x66, 0x0FD1, 0, 0, 0},
    {"psrldi128", K_XSH, 0x66, 0x0FD2, 0, 0, 0}, {"psrlqi128", K_XSH, 0x66, 0x0FD3, 0, 0, 0},
    {"psrawi128", K_XSH, 0x66, 0x0FE1, 0, 0, 0}, {"psradi128", K_XSH, 0x66, 0x0FE2, 0, 0, 0},
    {"pslldqi128", K_XSB, 0x66, 0x0F73, 7, 0, 0}, {"psrldqi128", K_XSB, 0x66, 0x0F73, 3, 0, 0},
    {"pshufd", K_XI, 0x66, 0x0F70, 0, 0, 0}, {"pshuflw", K_XI, 0xF2, 0x0F70, 0, 0, 0},
    {"pshufhw", K_XI, 0xF3, 0x0F70, 0, 0, 0}, {"pmovmskb128", K_IX, 0x66, 0x0FD7, 0, 0, 0},
    {"pextrw128", K_MISC, 0, 0, MI_PEXTRW128, 0, 0}, {"pinsrw128", K_MISC, 0, 0, MI_PINSRW128, 0, 0},
    {"maskmovdqu", K_MISC, 0, 0, MI_MASKMOVDQU, 0, 0},
    {"stmxcsr_m", K_P, 0, 0x0FAE, 3, 0, 0}, {"ldmxcsr_m", K_P, 0, 0x0FAE, 2, 0, 0},
    {"clflush", K_P, 0, 0x0FAE, 7, 0, 0}, {"lfence", K_ZERO, 0, 0x0FAE, 0xE8, 0, 0},
    {"mfence", K_ZERO, 0, 0x0FAE, 0xF0, 0, 0}, {"sfence", K_ZERO, 0, 0x0FAE, 0xF8, 0, 0},
    {"pause", K_ZERO, 0, 0xF390, 0, 0, 0},
    // SSE3
    {"addsubps", K_XX, 0xF2, 0x0FD0, 0, 0, M3}, {"addsubpd", K_XX, 0x66, 0x0FD0, 0, 0, M3},
    {"haddps", K_XX, 0xF2, 0x0F7C, 0, 0, M3}, {"haddpd", K_XX, 0x66, 0x0F7C, 0, 0, M3},
    {"hsubps", K_XX, 0xF2, 0x0F7D, 0, 0, M3}, {"hsubpd", K_XX, 0x66, 0x0F7D, 0, 0, M3},
    {"movshdup", K_X, 0xF3, 0x0F16, 0, 0, M3}, {"movsldup", K_X, 0xF3, 0x0F12, 0, 0, M3},
    {"movddup", K_X, 0xF2, 0x0F12, 0, 0, M3}, {"lddqu", K_X, 0xF2, 0x0FF0, 1, 0, M3},
    {"monitor", K_MISC, 0, 0, MI_MONITOR, 0, M3}, {"mwait", K_MISC, 0, 0, MI_MWAIT, 0, M3},
    // SSE4a・LZCNT / POPCNT（K10）
    {"extrq", K_XX, 0x66, 0x0F79, 0, 0, M4}, {"insertq", K_XX, 0xF2, 0x0F79, 0, 0, M4},
    {"extrqi", K_MISC, 0, 0, MI_EXTRQI, 0, M4}, {"insertqi", K_MISC, 0, 0, MI_INSERTQI, 0, M4},
    {"movntsd", K_ST, 0xF2, 0x0F2B, 0, 0, M4}, {"movntss", K_ST, 0xF3, 0x0F2B, 0, 0, M4},
    {"lzcnt16", K_R, 0xF3, 0x0FBD, 2, 0, ML}, {"lzcnt32", K_R, 0xF3, 0x0FBD, 0, 0, ML},
    {"lzcnt64", K_R, 0xF3, 0x0FBD, 0, 1, ML},
    {"popcntsi2", K_R, 0xF3, 0x0FB8, 0, 0, MP}, {"popcntdi2", K_R, 0xF3, 0x0FB8, 0, 1, MP},
    // SSSE3
    {"pshufb128", K_XX, 0x66, 0x3800, 0, 0, S3}, {"pshufb", K_MM, 0, 0x3800, 0, 0, S3},
    {"phaddw128", K_XX, 0x66, 0x3801, 0, 0, S3}, {"phaddw", K_MM, 0, 0x3801, 0, 0, S3},
    {"phaddd128", K_XX, 0x66, 0x3802, 0, 0, S3}, {"phaddd", K_MM, 0, 0x3802, 0, 0, S3},
    {"phaddsw128", K_XX, 0x66, 0x3803, 0, 0, S3}, {"phaddsw", K_MM, 0, 0x3803, 0, 0, S3},
    {"pmaddubsw128", K_XX, 0x66, 0x3804, 0, 0, S3}, {"pmaddubsw", K_MM, 0, 0x3804, 0, 0, S3},
    {"phsubw128", K_XX, 0x66, 0x3805, 0, 0, S3}, {"phsubw", K_MM, 0, 0x3805, 0, 0, S3},
    {"phsubd128", K_XX, 0x66, 0x3806, 0, 0, S3}, {"phsubd", K_MM, 0, 0x3806, 0, 0, S3},
    {"phsubsw128", K_XX, 0x66, 0x3807, 0, 0, S3}, {"phsubsw", K_MM, 0, 0x3807, 0, 0, S3},
    {"psignb128", K_XX, 0x66, 0x3808, 0, 0, S3}, {"psignb", K_MM, 0, 0x3808, 0, 0, S3},
    {"psignw128", K_XX, 0x66, 0x3809, 0, 0, S3}, {"psignw", K_MM, 0, 0x3809, 0, 0, S3},
    {"psignd128", K_XX, 0x66, 0x380A, 0, 0, S3}, {"psignd", K_MM, 0, 0x380A, 0, 0, S3},
    {"pmulhrsw128", K_XX, 0x66, 0x380B, 0, 0, S3}, {"pmulhrsw", K_MM, 0, 0x380B, 0, 0, S3},
    {"pabsb128", K_X, 0x66, 0x381C, 0, 0, S3}, {"pabsb", K_M1, 0, 0x381C, 0, 0, S3},
    {"pabsw128", K_X, 0x66, 0x381D, 0, 0, S3}, {"pabsw", K_M1, 0, 0x381D, 0, 0, S3},
    {"pabsd128", K_X, 0x66, 0x381E, 0, 0, S3}, {"pabsd", K_M1, 0, 0x381E, 0, 0, S3},
    {"palignrb128", K_XXI, 0x66, 0x3A0F, 0, 0, S3}, {"palignrb", K_MISC, 0, 0, MI_PALIGNR, 0, S3},
    // SSE4.1
    {"pblendw128", K_XXI, 0x66, 0x3A0E, 0, 0, S1}, {"blendpd", K_XXI, 0x66, 0x3A0D, 0, 0, S1},
    {"blendps", K_XXI, 0x66, 0x3A0C, 0, 0, S1}, {"insertps128", K_XXI, 0x66, 0x3A21, 0, 0, S1},
    {"dpps", K_XXI, 0x66, 0x3A40, 0, 0, S1}, {"dppd", K_XXI, 0x66, 0x3A41, 0, 0, S1},
    {"mpsadbw128", K_XXI, 0x66, 0x3A42, 0, 0, S1}, {"roundss", K_XXI, 0x66, 0x3A0A, 0, 0, S1},
    {"roundsd", K_XXI, 0x66, 0x3A0B, 0, 0, S1}, {"roundps", K_XI, 0x66, 0x3A08, 0, 0, S1},
    {"roundpd", K_XI, 0x66, 0x3A09, 0, 0, S1}, {"pblendvb128", K_BLND, 0x66, 0x3810, 0, 0, S1},
    {"blendvps", K_BLND, 0x66, 0x3814, 0, 0, S1}, {"blendvpd", K_BLND, 0x66, 0x3815, 0, 0, S1},
    {"ptestz128", K_TEST, 0x66, 0x3817, CC_E, 0, S1}, {"ptestc128", K_TEST, 0x66, 0x3817, CC_B, 0, S1},
    {"ptestnzc128", K_TEST, 0x66, 0x3817, CC_A, 0, S1}, {"pmuldq128", K_XX, 0x66, 0x3828, 0, 0, S1},
    {"pcmpeqq", K_XX, 0x66, 0x3829, 0, 0, S1}, {"packusdw128", K_XX, 0x66, 0x382B, 0, 0, S1},
    {"pminsb128", K_XX, 0x66, 0x3838, 0, 0, S1}, {"pminsd128", K_XX, 0x66, 0x3839, 0, 0, S1},
    {"pminuw128", K_XX, 0x66, 0x383A, 0, 0, S1}, {"pminud128", K_XX, 0x66, 0x383B, 0, 0, S1},
    {"pmaxsb128", K_XX, 0x66, 0x383C, 0, 0, S1}, {"pmaxsd128", K_XX, 0x66, 0x383D, 0, 0, S1},
    {"pmaxuw128", K_XX, 0x66, 0x383E, 0, 0, S1}, {"pmaxud128", K_XX, 0x66, 0x383F, 0, 0, S1},
    {"pmulld128", K_XX, 0x66, 0x3840, 0, 0, S1}, {"phminposuw128", K_X, 0x66, 0x3841, 0, 0, S1},
    {"movntdqa", K_X, 0x66, 0x382A, 2, 0, S1}, {"pmovsxbw128", K_X, 0x66, 0x3820, 0, 0, S1},
    {"pmovsxbd128", K_X, 0x66, 0x3821, 0, 0, S1}, {"pmovsxbq128", K_X, 0x66, 0x3822, 0, 0, S1},
    {"pmovsxwd128", K_X, 0x66, 0x3823, 0, 0, S1}, {"pmovsxwq128", K_X, 0x66, 0x3824, 0, 0, S1},
    {"pmovsxdq128", K_X, 0x66, 0x3825, 0, 0, S1}, {"pmovzxbw128", K_X, 0x66, 0x3830, 0, 0, S1},
    {"pmovzxbd128", K_X, 0x66, 0x3831, 0, 0, S1}, {"pmovzxbq128", K_X, 0x66, 0x3832, 0, 0, S1},
    {"pmovzxwd128", K_X, 0x66, 0x3833, 0, 0, S1}, {"pmovzxwq128", K_X, 0x66, 0x3834, 0, 0, S1},
    {"pmovzxdq128", K_X, 0x66, 0x3835, 0, 0, S1}, {"pextrb128", K_PXR, 0x66, 0x3A14, 0, 0, S1},
    {"pextrd128", K_PXR, 0x66, 0x3A16, 0, 0, S1}, {"pextrq128", K_PXR, 0x66, 0x3A16, 0, 1, S1},
    {"extractps128", K_PXR, 0x66, 0x3A17, 0, 0, S1}, {"pinsrb128", K_PIN, 0x66, 0x3A20, 0, 0, S1},
    {"pinsrd128", K_PIN, 0x66, 0x3A22, 0, 0, S1}, {"pinsrq128", K_PIN, 0x66, 0x3A22, 0, 1, S1},
    // SSE4.2
    {"pcmpgtq", K_XX, 0x66, 0x3837, 0, 0, S2}, {"crc32qi", K_CRC, 0xF2, 0x38F0, 1, 0, S2},
    {"crc32hi", K_CRC, 0xF2, 0x38F1, 2, 0, S2}, {"crc32si", K_CRC, 0xF2, 0x38F1, 4, 0, S2},
    {"crc32di", K_CRC, 0xF2, 0x38F1, 8, 1, S2}, {"pcmpistri128", K_STR, 0x66, 0x3A63, 0xFE, 0, S2},
    {"pcmpistrm128", K_STR, 0x66, 0x3A62, 0xFF, 0, S2}, {"pcmpistria128", K_STR, 0x66, 0x3A63, CC_A, 0, S2},
    {"pcmpistric128", K_STR, 0x66, 0x3A63, CC_B, 0, S2}, {"pcmpistrio128", K_STR, 0x66, 0x3A63, CC_O, 0, S2},
    {"pcmpistris128", K_STR, 0x66, 0x3A63, CC_S, 0, S2}, {"pcmpistriz128", K_STR, 0x66, 0x3A63, CC_E, 0, S2},
    {"pcmpestri128", K_STRL, 0x66, 0x3A61, 0xFE, 0, S2}, {"pcmpestrm128", K_STRL, 0x66, 0x3A60, 0xFF, 0, S2},
    {"pcmpestria128", K_STRL, 0x66, 0x3A61, CC_A, 0, S2}, {"pcmpestric128", K_STRL, 0x66, 0x3A61, CC_B, 0, S2},
    {"pcmpestrio128", K_STRL, 0x66, 0x3A61, CC_O, 0, S2}, {"pcmpestris128", K_STRL, 0x66, 0x3A61, CC_S, 0, S2},
    {"pcmpestriz128", K_STRL, 0x66, 0x3A61, CC_E, 0, S2},
    // AES・PCLMULQDQ・CMPXCHG16B
    {"aesenc128", K_XX, 0x66, 0x38DC, 0, 0, AE}, {"aesenclast128", K_XX, 0x66, 0x38DD, 0, 0, AE},
    {"aesdec128", K_XX, 0x66, 0x38DE, 0, 0, AE}, {"aesdeclast128", K_XX, 0x66, 0x38DF, 0, 0, AE},
    {"aesimc128", K_X, 0x66, 0x38DB, 0, 0, AE}, {"aeskeygenassist128", K_XI, 0x66, 0x3ADF, 0, 0, AE},
    {"pclmulqdq128", K_XXI, 0x66, 0x3A44, 0, 0, AE}, {"cmpxchg16b", K_MISC, 0, 0, MI_CX16, 0, SGCC_X64_CX16},
    // MMX
    {"paddb", K_MM, 0, 0x0FFC, 0, 0, 0}, {"paddw", K_MM, 0, 0x0FFD, 0, 0, 0},
    {"paddd", K_MM, 0, 0x0FFE, 0, 0, 0}, {"paddq", K_MM, 0, 0x0FD4, 0, 0, 0},
    {"paddsb", K_MM, 0, 0x0FEC, 0, 0, 0}, {"paddsw", K_MM, 0, 0x0FED, 0, 0, 0},
    {"paddusb", K_MM, 0, 0x0FDC, 0, 0, 0}, {"paddusw", K_MM, 0, 0x0FDD, 0, 0, 0},
    {"psubb", K_MM, 0, 0x0FF8, 0, 0, 0}, {"psubw", K_MM, 0, 0x0FF9, 0, 0, 0},
    {"psubd", K_MM, 0, 0x0FFA, 0, 0, 0}, {"psubq", K_MM, 0, 0x0FFB, 0, 0, 0},
    {"psubsb", K_MM, 0, 0x0FE8, 0, 0, 0}, {"psubsw", K_MM, 0, 0x0FE9, 0, 0, 0},
    {"psubusb", K_MM, 0, 0x0FD8, 0, 0, 0}, {"psubusw", K_MM, 0, 0x0FD9, 0, 0, 0},
    {"pmullw", K_MM, 0, 0x0FD5, 0, 0, 0}, {"pmulhw", K_MM, 0, 0x0FE5, 0, 0, 0},
    {"pmaddwd", K_MM, 0, 0x0FF5, 0, 0, 0}, {"pmuludq", K_MM, 0, 0x0FF4, 0, 0, 0},
    {"pand", K_MM, 0, 0x0FDB, 0, 0, 0}, {"pandn", K_MM, 0, 0x0FDF, 0, 0, 0},
    {"por", K_MM, 0, 0x0FEB, 0, 0, 0}, {"pxor", K_MM, 0, 0x0FEF, 0, 0, 0},
    {"pcmpeqb", K_MM, 0, 0x0F74, 0, 0, 0}, {"pcmpeqw", K_MM, 0, 0x0F75, 0, 0, 0},
    {"pcmpeqd", K_MM, 0, 0x0F76, 0, 0, 0}, {"pcmpgtb", K_MM, 0, 0x0F64, 0, 0, 0},
    {"pcmpgtw", K_MM, 0, 0x0F65, 0, 0, 0}, {"pcmpgtd", K_MM, 0, 0x0F66, 0, 0, 0},
    {"packsswb", K_MM, 0, 0x0F63, 0, 0, 0}, {"packssdw", K_MM, 0, 0x0F6B, 0, 0, 0},
    {"packuswb", K_MM, 0, 0x0F67, 0, 0, 0},
    {"punpckhbw", K_MM, 0, 0x0F68, 0, 0, 0}, {"punpckhwd", K_MM, 0, 0x0F69, 0, 0, 0},
    {"punpckhdq", K_MM, 0, 0x0F6A, 0, 0, 0}, {"punpcklbw", K_MM, 0, 0x0F60, 0, 0, 0},
    {"punpcklwd", K_MM, 0, 0x0F61, 0, 0, 0}, {"punpckldq", K_MM, 0, 0x0F62, 0, 0, 0},
    {"pavgb", K_MM, 0, 0x0FE0, 0, 0, 0}, {"pavgw", K_MM, 0, 0x0FE3, 0, 0, 0},
    {"pmaxub", K_MM, 0, 0x0FDE, 0, 0, 0}, {"pminub", K_MM, 0, 0x0FDA, 0, 0, 0},
    {"pmaxsw", K_MM, 0, 0x0FEE, 0, 0, 0}, {"pminsw", K_MM, 0, 0x0FEA, 0, 0, 0},
    {"pmulhuw", K_MM, 0, 0x0FE4, 0, 0, 0}, {"psadbw", K_MM, 0, 0x0FF6, 0, 0, 0},
    {"psllw", K_MSH, 0, 0x0FF1, 0, 0, 0}, {"pslld", K_MSH, 0, 0x0FF2, 0, 0, 0},
    {"psllq", K_MSH, 0, 0x0FF3, 0, 0, 0}, {"psrlw", K_MSH, 0, 0x0FD1, 0, 0, 0},
    {"psrld", K_MSH, 0, 0x0FD2, 0, 0, 0}, {"psrlq", K_MSH, 0, 0x0FD3, 0, 0, 0},
    {"psraw", K_MSH, 0, 0x0FE1, 0, 0, 0}, {"psrad", K_MSH, 0, 0x0FE2, 0, 0, 0},
    {"emms", K_ZERO, 0, 0x0F77, 0, 0, 0}, {"femms", K_ZERO, 0, 0x0F0E, 0, 0, DN},
    {"movd_to_mm", K_MISC, 0, 0, MI_MOVD_TO, 0, 0}, {"movd_from_mm", K_MISC, 0, 0, MI_MOVD_FROM, 0, 0},
    {"pmovmskb", K_MISC, 0, 0, MI_PMOVMSKB, 0, 0}, {"pshufw", K_MISC, 0, 0, MI_PSHUFW, 0, 0},
    {"pextrw", K_MISC, 0, 0, MI_PEXTRW, 0, 0}, {"pinsrw", K_MISC, 0, 0, MI_PINSRW, 0, 0},
    {"movntq", K_MISC, 0, 0, MI_MOVNTQ, 0, 0}, {"maskmovq", K_MISC, 0, 0, MI_MASKMOVQ, 0, 0},
    {"prefetch", K_MISC, 0, 0, MI_PREFETCH, 0, 0},
    {"prefetch3d", K_P, 0, 0x0F0D, 0, 0, DN}, {"prefetchw3d", K_P, 0, 0x0F0D, 1, 0, DN},
    // 3DNow! と、その拡張（op が接尾の番号）
    {"pf2id", K_3D1, 0, 0x1D, 0, 0, DN}, {"pi2fd", K_3D1, 0, 0x0D, 0, 0, DN},
    {"pfrcp", K_3D1, 0, 0x96, 0, 0, DN}, {"pfrsqrt", K_3D1, 0, 0x97, 0, 0, DN},
    {"pf2iw", K_3D1, 0, 0x1C, 0, 0, DN}, {"pi2fw", K_3D1, 0, 0x0C, 0, 0, DN},
    {"pswapd", K_3D1, 0, 0xBB, 0, 0, DN},
    {"pavgusb", K_3D2, 0, 0xBF, 0, 0, DN}, {"pfacc", K_3D2, 0, 0xAE, 0, 0, DN},
    {"pfadd", K_3D2, 0, 0x9E, 0, 0, DN}, {"pfcmpeq", K_3D2, 0, 0xB0, 0, 0, DN},
    {"pfcmpge", K_3D2, 0, 0x90, 0, 0, DN}, {"pfcmpgt", K_3D2, 0, 0xA0, 0, 0, DN},
    {"pfmax", K_3D2, 0, 0xA4, 0, 0, DN}, {"pfmin", K_3D2, 0, 0x94, 0, 0, DN},
    {"pfmul", K_3D2, 0, 0xB4, 0, 0, DN}, {"pfrcpit1", K_3D2, 0, 0xA6, 0, 0, DN},
    {"pfrcpit2", K_3D2, 0, 0xB6, 0, 0, DN}, {"pfrsqit1", K_3D2, 0, 0xA7, 0, 0, DN},
    {"pfsub", K_3D2, 0, 0x9A, 0, 0, DN}, {"pfsubr", K_3D2, 0, 0xAA, 0, 0, DN},
    {"pmulhrw", K_3D2, 0, 0xB7, 0, 0, DN}, {"pfnacc", K_3D2, 0, 0x8A, 0, 0, DN},
    {"pfpnacc", K_3D2, 0, 0x8E, 0, 0, DN},
};
#undef M3
#undef M4
#undef MP
#undef ML
#undef S3
#undef S1
#undef S2
#undef AE
#undef DN

// 即値の引数。-O0 では 1 + 1 や _MM_SHUFFLE(...) が式のまま届くので、ここで計算する
static bool simd_const(const sgcc_node_t *n, int64_t *out) {
    int64_t a = 0, b = 0;
    if (!n || !n->ty || !sgcc_is_int(n->ty)) return false;
    if (n->kind == ND_NUM) { *out = n->ival; return true; }
    if (!simd_const(n->lhs, &a)) return false;
    switch (n->kind) {
    case ND_CAST: *out = (n->ty->size == 1) ? (n->ty->is_unsigned ? (int64_t)(uint8_t)a : (int64_t)(int8_t)a) : a; return true;
    case ND_NEG: *out = (int64_t)(0u - (uint64_t)a); return true;
    case ND_BITNOT: *out = ~a; return true;
    case ND_LOGNOT: *out = !a; return true;
    default: break;
    }
    if (n->kind == ND_COND || !simd_const(n->rhs, &b)) return false;
    switch (n->kind) {
    case ND_ADD: *out = (int64_t)((uint64_t)a + (uint64_t)b); return true;
    case ND_SUB: *out = (int64_t)((uint64_t)a - (uint64_t)b); return true;
    case ND_MUL: *out = (int64_t)((uint64_t)a * (uint64_t)b); return true;
    case ND_DIV: if (b <= 0) return false; *out = a / b; return true;
    case ND_MOD: if (b <= 0) return false; *out = a % b; return true;
    case ND_BITAND: *out = a & b; return true;
    case ND_BITOR: *out = a | b; return true;
    case ND_BITXOR: *out = a ^ b; return true;
    case ND_SHL: *out = (int64_t)((uint64_t)a << (b & 63)); return true;
    case ND_SHR: *out = a >> (b & 63); return true;
    default: return false;
    }
}
static unsigned simd_imm8(sgcc_diag_t *diag, const sgcc_node_t *call, const sgcc_node_t *arg) {
    int64_t v = 0;
    if (!simd_const(arg, &v)) sgcc_error(diag, NULL, call->line, "'%s' needs a constant", call->func_name);
    return (unsigned)v & 0xFFu;
}
