"""test_sgcc_i386.py と test_sgcc_x86_64.py で使う SIMD の確認プログラムと期待値。

EXPECT は gcc 11（-O0）で作った同じプログラムの出力で、sgcc とは独立に求めたもの。
"""

SIMD_C = r"""
#include <stdio.h>
#include <string.h>
#include <emmintrin.h>
#ifdef __SSE3__
#include <pmmintrin.h>
#endif
#ifdef __SSSE3__
#include <tmmintrin.h>
#endif
#ifdef __SSE4_1__
#include <smmintrin.h>
#endif
#ifdef __SSE4_2__
#include <nmmintrin.h>
#endif
#ifdef __POPCNT__
#include <popcntintrin.h>
#endif
#ifdef __AES__
#include <wmmintrin.h>
#endif
static void show(const char *tag, const void *p, int n) {
    const unsigned char *b = (const unsigned char *)p;
    printf("%s ", tag);
    for (int i = 0; i < n; i++) printf("%02x", b[i]);
    printf("\n");
}
#define I(tag, e) do { __m128i r_ = (e); show(tag, &r_, 16); } while (0)
#define D(tag, e) do { __m128d r_ = (e); show(tag, &r_, 16); } while (0)
#define F(tag, e) do { __m128 r_ = (e); show(tag, &r_, 16); } while (0)
int main(void) {
    unsigned char raw[64], mem[32];
    for (int i = 0; i < 64; i++) raw[i] = (unsigned char)(i * 37 + 11);
    memset(mem, 0, sizeof mem);
    __m128i a = _mm_loadu_si128((const __m128i *)raw), b = _mm_loadu_si128((const __m128i *)(raw + 17));
    __m128d x = _mm_setr_pd(1.5, -2.25), y = _mm_setr_pd(4.0, 0.5);
    __m128 f = _mm_setr_ps(1.5f, -2.5f, 3.75f, 100.0f), g = _mm_setr_ps(2.0f, 0.5f, -4.0f, 8.0f);
    I("paddq", _mm_add_epi64(a, b)); I("psubusb", _mm_subs_epu8(a, b)); I("pmaddwd", _mm_madd_epi16(a, b));
    I("pmuludq", _mm_mul_epu32(a, b)); I("psadbw", _mm_sad_epu8(a, b)); I("packuswb", _mm_packus_epi16(a, b));
    I("punpckhqdq", _mm_unpackhi_epi64(a, b)); I("pshufd", _mm_shuffle_epi32(a, _MM_SHUFFLE(0, 1, 2, 3)));
    I("pshufhw", _mm_shufflehi_epi16(a, 1 + 2 * 4)); I("pslldq", _mm_slli_si128(a, 2 + 3)); I("psrlq", _mm_srli_epi64(a, 9));
    I("psraw", _mm_sra_epi16(a, _mm_cvtsi32_si128(3))); I("pcmpgtb", _mm_cmpgt_epi8(a, b)); I("pandn", _mm_andnot_si128(a, b));
    D("addpd", _mm_add_pd(x, y)); D("divsd", _mm_div_sd(x, y)); D("sqrtpd", _mm_sqrt_pd(y)); D("cmpltpd", _mm_cmplt_pd(x, y));
    D("shufpd", _mm_shuffle_pd(x, y, 1)); D("cvtps2pd", _mm_cvtps_pd(f)); F("cvtpd2ps", _mm_cvtpd_ps(x));
    I("cvtps2dq", _mm_cvtps_epi32(f)); I("cvttpd2dq", _mm_cvttpd_epi32(x)); F("cvtdq2ps", _mm_cvtepi32_ps(a));
    I("pinsrw", _mm_insert_epi16(a, 0x1234, 5)); F("mulps", _mm_mul_ps(f, g));
    _mm_maskmoveu_si128(a, b, (char *)mem); show("maskmovdqu", mem, 16);
    _mm_storel_pd((double *)mem, x); _mm_storeh_pd((double *)(mem + 8), y); show("movlpd", mem, 16);
    printf("scalar %d %x %d %d %d %d\n", _mm_movemask_pd(x), (unsigned)_mm_movemask_epi8(a), _mm_cvtsd_si32(x), _mm_cvttsd_si32(x),
           _mm_comilt_sd(x, y), _mm_extract_epi16(a, 1 + 2));
#ifdef __SSE3__
    D("haddpd", _mm_hadd_pd(x, y)); F("addsubps", _mm_addsub_ps(f, g)); F("hsubps", _mm_hsub_ps(f, g));
    F("movshdup", _mm_movehdup_ps(f)); D("movddup", _mm_movedup_pd(x)); I("lddqu", _mm_lddqu_si128((const __m128i *)(raw + 3)));
#endif
#ifdef __SSSE3__
    I("pshufb", _mm_shuffle_epi8(a, b)); I("palignr", _mm_alignr_epi8(a, b, 5)); I("phaddw", _mm_hadd_epi16(a, b));
    I("pmaddubsw", _mm_maddubs_epi16(a, b)); I("pabsd", _mm_abs_epi32(a)); I("psignb", _mm_sign_epi8(a, b));
#endif
#ifdef __SSE4_1__
    I("pmulld", _mm_mullo_epi32(a, b)); I("pblendw", _mm_blend_epi16(a, b, 0x5A)); I("pminuw", _mm_min_epu16(a, b));
    I("pmovsxbw", _mm_cvtepi8_epi16(a)); I("phminposuw", _mm_minpos_epu16(a)); I("mpsadbw", _mm_mpsadbw_epu8(a, b, 3));
    D("roundpd", _mm_floor_pd(x)); F("dpps", _mm_dp_ps(f, g, 0xF1)); I("blendvb", _mm_blendv_epi8(a, b, _mm_cmpgt_epi8(a, b)));
    printf("sse41 %x %d %d\n", (unsigned)_mm_extract_epi32(a, 2), _mm_testz_si128(a, b), _mm_testc_si128(a, a));
#endif
#ifdef __SSE4_2__
    I("pcmpgtq", _mm_cmpgt_epi64(a, b));
    printf("crc32 %x %x\n", _mm_crc32_u8(0xFFFFFFFFu, 'a'), _mm_crc32_u32(1u, 0x12345678u));
    printf("pcmpistri %d\n", _mm_cmpistri(_mm_setr_epi8('x', 'y', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
        _mm_setr_epi8('a', 'b', 'c', 'y', 'z', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0), _SIDD_CMP_EQUAL_ANY));
#endif
#ifdef __POPCNT__
    printf("popcnt %d\n", _mm_popcnt_u32(0xF0F0F001u));
#endif
#ifdef __AES__
    I("aesenc", _mm_aesenc_si128(a, b)); I("aesdeclast", _mm_aesdeclast_si128(a, b)); I("aeskeygen", _mm_aeskeygenassist_si128(a, 0x1B));
    I("pclmul", _mm_clmulepi64_si128(a, b, 0x10));
#endif
    printf("SIMD_END\n");
    return 0;
}
"""

# 機能（定義済みマクロ __名前__）ごとに増える行
EXPECT = {
    "SSE2": [
        "paddq 8bd51f6ab4fd4792db2570ba034e98e1",
        "psubusb 000000008b8b8b000000008b8b8b0000",
        "pmaddwd 92fe44e7fa7780eba28de8e58a8ddbe6",
        "pmuludq 801c3d40285e967278b818f7f25f330f",
        "psadbw ea03000000000000ea03000000000000",
        "packuswb ffff00ffff0000ff0000ff0000ffff00",
        "punpckhqdq 33587da2c7ec1136a8cdf2173c6186ab",
        "pshufd c7ec113633587da29fc4e90e0b30557a",
        "pshufhw 0b30557a9fc4e90e7da2c7ec33583358",
        "pslldq 00000000000b30557a9fc4e90e33587d",
        "psrlq 982abd4fe2740700ac3ed163f6081b00",
        "psraw 01064a0f93f8dd01060b4ff498fdc206",
        "pcmpgtb ffffffff000000ffffffff000000ffff",
        "pandn 80858a85003916818885821538018689",
        "addpd 0000000000001640000000000000fcbf",
        "divsd 000000000000d83f00000000000002c0",
        "sqrtpd 0000000000000040cd3b7f669ea0e63f",
        "cmpltpd ffffffffffffffffffffffffffffffff",
        "shufpd 00000000000002c00000000000001040",
        "cvtps2pd 000000000000f83f00000000000004c0",
        "cvtpd2ps 0000c03f000010c00000000000000000",
        "cvtps2dq 02000000feffffff0400000064000000",
        "cvttpd2dq 01000000feffffff0000000000000000",
        "cvtdq2ps 60aaf44e4a9c6e4d5005bbceb347584e",
        "pinsrw 0b30557a9fc4e90e33583412c7ec1136",
        "mulps 000040400000a0bf000070c100004844",
        "maskmovdqu 0b30557a0000000e33587d0000001136",
        "movlpd 000000000000f83f000000000000e03f",
        "scalar 2 3870 2 1 1 3817",
        "SIMD_END",
    ],
    "SSE3": [
        "haddpd 000000000000e8bf0000000000001240",
        "addsubps 000000bf000000c00000f8400000d842",
        "hsubps 000080400080c0c20000c03f000040c1",
        "movshdup 000020c0000020c00000c8420000c842",
        "movddup 000000000000f83f000000000000f83f",
        "lddqu 7a9fc4e90e33587da2c7ec11365b80a5",
    ],
    "SSSE3": [
        "pshufb 000000009f5811000000000ec7300000",
        "palignr 395e83a8cdf2173c6186ab0b30557a9f",
        "phaddw 60aa88d3b0fad8224a9572bc9ae5c20c",
        "pmaddubsw 70e9f8e51038b84ef0dcb807ff7ff8e5",
        "pabsd 0b30557a9fc4e90ecda7825dc7ec1136",
        "psignb f5d0ab869fc4e9f2cda883a2c7ecefca",
    ],
    "SSE4_1": [
        "pmulld 801c3d406cc36cc678b818f7a4e51454",
        "pblendw 0b30caef9fc45e83a8cd7da23c611136",
        "pminuw 0b30557a1439e90e3358f2173c611136",
        "pmovsxbw 0b00300055007a009fffc4ffe9ff0e00",
        "phminposuw e90e0300000000000000000000000000",
        "mpsadbw c40030006400f800c6010002a601b800",
        "roundpd 000000000000f03f00000000000008c0",
        "dpps 00b04444000000000000000000000000",
        "blendvb 80a5caef9fc4e983a8cdf2a2c7ec86ab",
        "sse41 a27d5833 0 1",
    ],
    "SSE4_2": [
        "pcmpgtq ffffffffffffffffffffffffffffffff",
        "crc32 3e2fbccf 2731fc8c",
        "pcmpistri 3",
    ],
    "POPCNT": [
        "popcnt 13",
    ],
    "AES": [
        "aesenc 08a9177b5f7185b22b3dfa3683b73694",
        "aesdeclast 1e26d9387a31bd99ce451f330d3f6d16",
        "aeskeygen db1c1eab071eabdbc6ce8205d58205c6",
        "pclmul b8bb6629e8340836f1f83c034bfeca06",
    ],
}
