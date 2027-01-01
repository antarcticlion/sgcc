// amd3dnow_emu.h — 3DNow! / 拡張 3DNow! の演算（0F 0F の接尾バイトごと）。run_pe32.c と run_pe64.c で使う
// MIT License
#ifndef AMD3DNOW_EMU_H
#define AMD3DNOW_EMU_H
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static bool amd3dnow_op(uint8_t suf, uint64_t dst64, uint64_t src64, uint64_t *out) {
    float df[2], sf[2], rf[2];
    int32_t di[2], si32[2], ri[2];
    uint32_t ru[2];
    memcpy(df, &dst64, 8); memcpy(sf, &src64, 8);
    memcpy(di, &dst64, 8); memcpy(si32, &src64, 8);
    uint64_t res64 = dst64;

    switch (suf) {
    case 0x0C: // PI2FW
        rf[0] = (float)(int16_t)(si32[0] & 0xFFFF);
        rf[1] = (float)(int16_t)(si32[1] & 0xFFFF);
        memcpy(&res64, rf, 8);
        break;
    case 0x0D: // PI2FD
        rf[0] = (float)si32[0];
        rf[1] = (float)si32[1];
        memcpy(&res64, rf, 8);
        break;
    case 0x1C: // PF2IW
        for (int i = 0; i < 2; i++) {
            float v = sf[i];
            if (v >= 32767.0f) ri[i] = 32767;
            else if (v <= -32768.0f) ri[i] = -32768;
            else ri[i] = (int32_t)(int16_t)v;
        }
        memcpy(&res64, ri, 8);
        break;
    case 0x1D: // PF2ID
        for (int i = 0; i < 2; i++) {
            float v = sf[i];
            if (v >= 2147483648.0f) ri[i] = 0x7FFFFFFF;
            else if (v <= -2147483648.0f) ri[i] = (int32_t)0x80000000u;
            else ri[i] = (int32_t)v;
        }
        memcpy(&res64, ri, 8);
        break;
    case 0x8A: // PFNACC
        rf[0] = df[0] - df[1]; rf[1] = sf[0] - sf[1];
        memcpy(&res64, rf, 8);
        break;
    case 0x8E: // PFPNACC
        rf[0] = df[0] - df[1]; rf[1] = sf[0] + sf[1];
        memcpy(&res64, rf, 8);
        break;
    case 0x90: // PFCMPGE
        ru[0] = (df[0] >= sf[0]) ? 0xFFFFFFFFu : 0u;
        ru[1] = (df[1] >= sf[1]) ? 0xFFFFFFFFu : 0u;
        memcpy(&res64, ru, 8);
        break;
    case 0x94: // PFMIN
        rf[0] = (df[0] < sf[0]) ? df[0] : sf[0];
        rf[1] = (df[1] < sf[1]) ? df[1] : sf[1];
        memcpy(&res64, rf, 8);
        break;
    case 0x96: // PFRCP
        rf[0] = rf[1] = 1.0f / sf[0];
        memcpy(&res64, rf, 8);
        break;
    case 0x97: // PFRSQRT
        rf[0] = rf[1] = 1.0f / sqrtf(sf[0] < 0.0f ? -sf[0] : sf[0]);
        memcpy(&res64, rf, 8);
        break;
    case 0x9A: // PFSUB
        rf[0] = df[0] - sf[0]; rf[1] = df[1] - sf[1];
        memcpy(&res64, rf, 8);
        break;
    case 0x9E: // PFADD
        rf[0] = df[0] + sf[0]; rf[1] = df[1] + sf[1];
        memcpy(&res64, rf, 8);
        break;
    case 0xA0: // PFCMPGT
        ru[0] = (df[0] > sf[0]) ? 0xFFFFFFFFu : 0u;
        ru[1] = (df[1] > sf[1]) ? 0xFFFFFFFFu : 0u;
        memcpy(&res64, ru, 8);
        break;
    case 0xA4: // PFMAX
        rf[0] = (df[0] > sf[0]) ? df[0] : sf[0];
        rf[1] = (df[1] > sf[1]) ? df[1] : sf[1];
        memcpy(&res64, rf, 8);
        break;
    case 0xA6: // PFRCPIT1
        rf[0] = 2.0f - df[0] * sf[0]; rf[1] = 2.0f - df[1] * sf[1];
        memcpy(&res64, rf, 8);
        break;
    case 0xA7: // PFRSQIT1
        rf[0] = 0.5f * (3.0f - df[0] * sf[0]); rf[1] = 0.5f * (3.0f - df[1] * sf[1]);
        memcpy(&res64, rf, 8);
        break;
    case 0xAA: // PFSUBR
        rf[0] = sf[0] - df[0]; rf[1] = sf[1] - df[1];
        memcpy(&res64, rf, 8);
        break;
    case 0xAE: // PFACC
        rf[0] = df[0] + df[1]; rf[1] = sf[0] + sf[1];
        memcpy(&res64, rf, 8);
        break;
    case 0xB0: // PFCMPEQ
        ru[0] = (df[0] == sf[0]) ? 0xFFFFFFFFu : 0u;
        ru[1] = (df[1] == sf[1]) ? 0xFFFFFFFFu : 0u;
        memcpy(&res64, ru, 8);
        break;
    case 0xB4: // PFMUL
        rf[0] = df[0] * sf[0]; rf[1] = df[1] * sf[1];
        memcpy(&res64, rf, 8);
        break;
    case 0xB6: // PFRCPIT2
        rf[0] = df[0] * sf[0]; rf[1] = df[1] * sf[1];
        memcpy(&res64, rf, 8);
        break;
    case 0xB7: { // PMULHRW
        int16_t a[4], b[4], r[4];
        memcpy(a, &dst64, 8); memcpy(b, &src64, 8);
        for (int i = 0; i < 4; i++)
            r[i] = (int16_t)(((int32_t)a[i] * (int32_t)b[i] + 0x8000) >> 16);
        memcpy(&res64, r, 8);
        break;
    }
    case 0xBB: // PSWAPD
        ru[0] = (uint32_t)si32[1]; ru[1] = (uint32_t)si32[0];
        memcpy(&res64, ru, 8);
        break;
    case 0xBF: { // PAVGUSB
        uint8_t a[8], b[8], r[8];
        memcpy(a, &dst64, 8); memcpy(b, &src64, 8);
        for (int i = 0; i < 8; i++) r[i] = (uint8_t)(((unsigned)a[i] + (unsigned)b[i] + 1u) >> 1);
        memcpy(&res64, r, 8);
        break;
    }
    default:
        return false;
    }
    *out = res64;
    return true;
}
#endif
