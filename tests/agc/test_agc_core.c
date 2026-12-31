// AGC のエミュレータ（agc_cpu.c）の単体試験: 標準の機械のバンクと、64K 語の拡張
// （ROM 64 バンク・RAM 256 バンク・頭つきの像）。test_sgcc_regress.py が組んで走らせる。
#include "agc_defs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int bad;
#define CK(e) do { if (!(e)) { printf("NG %d: %s\n", __LINE__, #e); bad++; } } while (0)
int main(void) {
  agc_cpu_t *c = malloc(sizeof *c);
  agc_cpu_init(c);
  /* standard: EB 3 bits, superbank only for 030..033 */
  for (int b = 0; b < 36; b++) agc_fixed_set(c, b, 5, (uint16_t)(b + 1));
  agc_fixed_set(c, 40, 5, 1); CK(agc_fixed_get(c, 40, 5) == 0);
  agc_mem_write(c, AGC_REG_EB, 077777); CK(agc_get_eb(c) == 03400);
  agc_mem_write(c, 01405, 0123); CK(c->erasable[7][5] == 0123);
  for (int feb = 0; feb < 8; feb++) for (int fb = 0; fb < 32; fb++) {
    c->channels[7] = (uint16_t)(feb << 4); agc_mem_write(c, AGC_REG_FB, (uint16_t)(fb << 10));
    int e = (feb >= 4 && fb >= 24 && fb < 28) ? fb + 8 : fb;
    CK(agc_mem_read(c, 02005) == e + 1);
  }
  uint8_t big[2 * (36864 + 1)] = {0};
  CK(agc_load_binary(c, big, sizeof big, AGC_BIN_AUTO, 0) == -1);
  /* extension */
  agc_cpu_init(c); agc_cpu_set_ext64(c, true); agc_cpu_reset(c); CK(c->ext64);
  for (int b = 0; b < 64; b++) agc_fixed_set(c, b, 5, (uint16_t)(b + 1));
  for (int feb = 0; feb < 8; feb++) for (int fb = 0; fb < 32; fb++) {
    c->channels[7] = (uint16_t)(feb << 4); agc_mem_write(c, AGC_REG_FB, (uint16_t)(fb << 10));
    int e = (feb >= 4 && fb >= 24) ? 32 + (feb - 4) * 8 + (fb - 24) : fb;
    CK(agc_mem_read(c, 02005) == e + 1);
  }
  for (uint32_t a = 0400; a < 65536; a++) {
    agc_mem_write(c, AGC_REG_EB, (uint16_t)((a & 037400u) + (a >> 14)));
    agc_mem_write(c, (uint16_t)(01400 + (a & 0377)), (uint16_t)((a * 7 + (a >> 9)) & 077777));
  }
  for (uint32_t a = 0400; a < 65536; a++) {
    agc_mem_write(c, AGC_REG_EB, (uint16_t)((a & 037400u) + (a >> 14)));
    CK(agc_mem_read(c, (uint16_t)(01400 + (a & 0377))) == ((a * 7 + (a >> 9)) & 077777));
  }
  CK(agc_mem_read(c, 0777) == ((0777 * 7 + (0777 >> 9)) & 077777));
  agc_mem_write(c, AGC_REG_EB, 077777); CK(agc_get_eb(c) == 037403);
  CK(agc_get_bb(c) == (agc_get_fb(c) | 7));
  agc_mem_write(c, AGC_REG_BB, 074002); CK(agc_get_eb(c) == 01000 && agc_get_fb(c) == 074000);
  /* header */
  static uint8_t img[16 + 2 * 65536] = { 0x89, 'A', 'G', 'X', 1 };
  for (int i = 0; i < 65536; i++) { unsigned v = (unsigned)(i * 3) & 077777; img[16 + 2 * i] = (uint8_t)(v >> 8); img[17 + 2 * i] = (uint8_t)v; }
  agc_cpu_init(c);
  CK(agc_load_binary(c, img, sizeof img, AGC_BIN_AUTO, 0) == 65536 && c->ext64);
  CK(c->fixed[2][1] == 3 && c->fixed[0][0] == ((2048 * 3) & 077777) && c->fixed[63][1023] == ((65535 * 3) & 077777));
  CK(agc_load_binary(c, img, sizeof img, AGC_BIN_VAGC, 0) == -1);
  /* full 36-bank images: flat is in bank order, a rope has parity in the low bit */
  static uint8_t full[2 * 36864];
  for (int rope = 0; rope < 2; rope++) {
    memset(full, 0, sizeof full);
    for (int i = 0; i < 3; i++) {
      const unsigned int at = (rope ? 0u : 2048u) + (unsigned int)i, w = 012340u + (unsigned int)i;
      const unsigned int v = rope ? (w << 1) | agc_odd_parity((uint16_t)w) : w;
      full[2 * at] = (uint8_t)(v >> 8); full[2 * at + 1] = (uint8_t)v;
    }
    agc_cpu_init(c);
    CK(agc_load_binary(c, full, sizeof full, AGC_BIN_AUTO, 0) == 36864 && !c->ext64);
    for (int i = 0; i < 3; i++) CK(c->fixed[2][i] == 012340 + i);
  }
  printf(bad ? "core NG %d\n" : "core OK\n", bad);
  free(c);
  return bad != 0;
}
