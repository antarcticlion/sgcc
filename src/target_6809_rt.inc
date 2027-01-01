// target_6809_rt.inc — 6809 の実行時: 起動・端末・ファイル・算術の補助 (MIT License)
// 1 かたまりは「名前:」で始まるアセンブラのソース。要る名前から辿って、足りないものだけを入れる。
// 引数は 2,S から。守るのは U・Y・DP・S。補助（__m09_*）の値は B・D・X:D で渡す。
typedef struct { const char *src, *os9; } m09_rt_t; // os9 が NULL なら両方に同じ。"" は無い

static const m09_rt_t k_m09_rt[] = {
// ---- 算術 ----
{"__m09_sext:\n LDX #0\n TSTA\n BPL .1\n LEAX -1,X\n.1: RTS\n", NULL},
{"__m09_negl:\n COMA\n COMB\n EXG D,X\n COMA\n COMB\n EXG D,X\n ADDD #1\n BCC .1\n LEAX 1,X\n.1: RTS\n", NULL},
{"__m09_absl:\n CMPX #0\n LBMI __m09_negl\n RTS\n", NULL},
// 戻り番地の上の 4 バイト（右の値）を捨てて戻る
{"__m09_ret4:\n PSHS U\n LDU 2,S\n STU 6,S\n PULS U\n LEAS 4,S\n RTS\n", NULL},
{"__m09_mul:\n PSHS D,X\n LDA ,S\n LDB 3,S\n MUL\n STB ,S\n LDA 1,S\n LDB 2,S\n MUL\n ADDB ,S\n STB ,S\n"
 " LDA 1,S\n LDB 3,S\n MUL\n ADDA ,S\n LEAS 4,S\n RTS\n", NULL},
{"__m09_mull:\n PSHS D,X\n LEAS -4,S\n" // 積 0..3、左 l1 l0 l3 l2 = 4..7、右 r3 r2 r1 r0 = 10..13
 " LDA 5,S\n LDB 13,S\n MUL\n STD 2,S\n LDA 4,S\n LDB 12,S\n MUL\n STD ,S\n"
 " LDA 5,S\n LDB 12,S\n MUL\n ADDD 1,S\n STD 1,S\n BCC .1\n INC ,S\n"
 ".1: LDA 4,S\n LDB 13,S\n MUL\n ADDD 1,S\n STD 1,S\n BCC .2\n INC ,S\n"
 ".2: LDD 6,S\n BNE .3\n LDD 10,S\n BEQ .4\n"
 ".3: LDA 7,S\n LDB 13,S\n MUL\n ADDD ,S\n STD ,S\n LDA 5,S\n LDB 11,S\n MUL\n ADDD ,S\n STD ,S\n"
 " LDA 6,S\n LDB 13,S\n MUL\n ADDB ,S\n STB ,S\n LDA 5,S\n LDB 10,S\n MUL\n ADDB ,S\n STB ,S\n"
 " LDA 7,S\n LDB 12,S\n MUL\n ADDB ,S\n STB ,S\n LDA 4,S\n LDB 11,S\n MUL\n ADDB ,S\n STB ,S\n"
 ".4: LDX ,S\n LDD 2,S\n LEAS 8,S\n LBRA __m09_ret4\n", NULL},
// D / X: D = 商、X = 余り
{"__m09_udiv:\n PSHS D,X\n LDB #16\n PSHS B\n TST 1,S\n BNE .0\n LDA 2,S\n CLRB\n STD 1,S\n LDB #8\n STB ,S\n"
 ".0: CLRA\n CLRB\n"
 ".1: ASL 2,S\n ROL 1,S\n ROLB\n ROLA\n BCS .2\n CMPD 3,S\n BLO .3\n"
 ".2: SUBD 3,S\n INC 2,S\n"
 ".3: DEC ,S\n BNE .1\n TFR D,X\n LDD 1,S\n LEAS 5,S\n RTS\n", NULL},
{"__m09_sdiv:\n PSHS D,X\n EORA 2,S\n PSHS A\n LDD 3,S\n BPL .1\n NEGA\n NEGB\n SBCA #0\n.1: TFR D,X\n"
 " LDD 1,S\n BPL .2\n NEGA\n NEGB\n SBCA #0\n.2: LBSR __m09_udiv\n TST 1,S\n BPL .3\n"
 " EXG D,X\n NEGA\n NEGB\n SBCA #0\n EXG D,X\n"
 ".3: TST ,S\n BPL .4\n NEGA\n NEGB\n SBCA #0\n.4: LEAS 5,S\n RTS\n", NULL},
// 積んだ 4 バイト（2,S）を 8,S の 4 バイトで割る。商は元の場所、余りは X:D
{"__m09_divcore:\n CLRA\n CLRB\n PSHS D\n PSHS D\n LDB #32\n PSHS B\n"
 ".0: LDA 7,S\n BNE .1\n LDX 8,S\n STX 7,S\n LDA 10,S\n STA 9,S\n CLR 10,S\n LDA ,S\n SUBA #8\n STA ,S\n BNE .0\n"
 " LDX #0\n CLRB\n LEAS 5,S\n RTS\n"
 ".1: LDX 13,S\n BNE .4\n CLRA\n CLRB\n" // 割る数が 16 ビット
 ".2: ASL 10,S\n ROL 9,S\n ROL 8,S\n ROL 7,S\n ROLB\n ROLA\n BCS .3\n CMPD 15,S\n BLO .9\n"
 ".3: SUBD 15,S\n INC 10,S\n"
 ".9: DEC ,S\n BNE .2\n LDX #0\n LEAS 5,S\n RTS\n"
 ".4: ASL 10,S\n ROL 9,S\n ROL 8,S\n ROL 7,S\n ROL 4,S\n ROL 3,S\n ROL 2,S\n ROL 1,S\n BCS .5\n"
 " LDD 3,S\n SUBD 15,S\n TFR D,X\n LDD 1,S\n SBCB 14,S\n SBCA 13,S\n BCS .7\n STX 3,S\n BRA .6\n"
 ".5: LDD 3,S\n SUBD 15,S\n STD 3,S\n LDD 1,S\n SBCB 14,S\n SBCA 13,S\n"
 ".6: STD 1,S\n INC 10,S\n"
 ".7: DEC ,S\n BNE .4\n LDX 1,S\n LDD 3,S\n LEAS 5,S\n RTS\n", NULL},
{"__m09_udivl:\n PSHS D\n PSHS X\n LBSR __m09_divcore\n PULS X\n PULS D\n LBRA __m09_ret4\n", NULL},
{"__m09_umodl:\n PSHS D\n PSHS X\n LBSR __m09_divcore\n LEAS 4,S\n LBRA __m09_ret4\n", NULL},
#define M09_RT_SDIV(head, fn)                                                                 \
    head " PSHS A\n LDX 7,S\n LDD 9,S\n LBSR __m09_absl\n PSHS D\n PSHS X\n LDX 5,S\n LDD 7,S\n" \
    " LBSR __m09_absl\n LBSR " fn "\n TST ,S\n BPL .1\n LBSR __m09_negl\n.1: LEAS 5,S\n LBRA __m09_ret4\n"
{M09_RT_SDIV("__m09_sdivl:\n PSHS D\n PSHS X\n LDA ,S\n EORA 6,S\n", "__m09_udivl"), NULL},
{M09_RT_SDIV("__m09_smodl:\n PSHS D\n PSHS X\n LDA ,S\n", "__m09_umodl"), NULL},
{"__m09_shl7: ASLB\n ROLA\n__m09_shl6: ASLB\n ROLA\n__m09_shl5: ASLB\n ROLA\n__m09_shl4: ASLB\n ROLA\n"
 "__m09_shl3: ASLB\n ROLA\n__m09_shl2: ASLB\n ROLA\n ASLB\n ROLA\n RTS\n", NULL},
{"__m09_shr7: LSRA\n RORB\n__m09_shr6: LSRA\n RORB\n__m09_shr5: LSRA\n RORB\n__m09_shr4: LSRA\n RORB\n"
 "__m09_shr3: LSRA\n RORB\n__m09_shr2: LSRA\n RORB\n LSRA\n RORB\n RTS\n", NULL},
{"__m09_sar7: ASRA\n RORB\n__m09_sar6: ASRA\n RORB\n__m09_sar5: ASRA\n RORB\n__m09_sar4: ASRA\n RORB\n"
 "__m09_sar3: ASRA\n RORB\n__m09_sar2: ASRA\n RORB\n ASRA\n RORB\n RTS\n", NULL},
#define M09_RT_SH(nm, op1, op2)                                                               \
    nm ":\n CLRA\n TFR D,X\n LDD 2,S\n LEAX ,X\n BEQ .2\n.1: " op1 "\n " op2 "\n LEAX -1,X\n BNE .1\n"  \
    ".2: PULS X\n LEAS 2,S\n JMP ,X\n"
{M09_RT_SH("__m09_shl", "ASLB", "ROLA"), NULL},
{M09_RT_SH("__m09_shr", "LSRA", "RORB"), NULL},
{M09_RT_SH("__m09_sar", "ASRA", "RORB"), NULL},
{"__m09_shll:\n.0: CMPB #8\n BLO .1\n LDX 3,S\n STX 2,S\n LDA 5,S\n STA 4,S\n CLR 5,S\n SUBB #8\n BRA .0\n"
 ".1: TSTB\n BEQ .3\n.2: ASL 5,S\n ROL 4,S\n ROL 3,S\n ROL 2,S\n DECB\n BNE .2\n"
 ".3: LDX 2,S\n LDD 4,S\n LBRA __m09_ret4\n", NULL},
{"__m09_shrl:\n.0: CMPB #8\n BLO .1\n LDX 3,S\n STX 4,S\n LDA 2,S\n STA 3,S\n CLR 2,S\n SUBB #8\n BRA .0\n"
 ".1: TSTB\n BEQ .3\n.2: LSR 2,S\n ROR 3,S\n ROR 4,S\n ROR 5,S\n DECB\n BNE .2\n"
 ".3: LDX 2,S\n LDD 4,S\n LBRA __m09_ret4\n", NULL},
{"__m09_sarl:\n.0: CMPB #8\n BLO .1\n LDX 3,S\n STX 4,S\n LDA 2,S\n STA 3,S\n ROLA\n LDA #0\n SBCA #0\n STA 2,S\n"
 " SUBB #8\n BRA .0\n"
 ".1: TSTB\n BEQ .3\n.2: ASR 2,S\n ROR 3,S\n ROR 4,S\n ROR 5,S\n DECB\n BNE .2\n"
 ".3: LDX 2,S\n LDD 4,S\n LBRA __m09_ret4\n", NULL},
// ---- メモリと文字列 ----
// 先 X、長さ D、元は積む（呼ばれた側が片づける）。X は先のまま
{"__m09_copy:\n PSHS X,Y,U\n LDU 8,S\n TFR D,Y\n LSRB\n BCC .1\n LDA ,U+\n STA ,X+\n"
 ".1: LSRB\n BCC .2\n LDA ,U+\n STA ,X+\n LDA ,U+\n STA ,X+\n"
 ".2: LSRB\n BCC .3\n LDD ,U++\n STD ,X++\n LDD ,U++\n STD ,X++\n"
 ".3: TFR Y,D\n LSRA\n RORB\n LSRA\n RORB\n LSRA\n RORB\n TFR D,Y\n LEAY ,Y\n BEQ .5\n"
 ".4: LDD ,U\n STD ,X\n LDD 2,U\n STD 2,X\n LDD 4,U\n STD 4,X\n LDD 6,U\n STD 6,X\n"
 " LEAU 8,U\n LEAX 8,X\n LEAY -1,Y\n BNE .4\n"
 ".5: PULS X,Y,U\n LDD ,S++\n STD ,S\n RTS\n", NULL},
{"memcpy:\n LDX 4,S\n PSHS X\n LDX 4,S\n LDD 8,S\n LBSR __m09_copy\n TFR X,D\n RTS\n", NULL},
// 先 - 元（符号なし）が長さ以上なら memcpy と同じ。ほかは後ろから写す
{"memmove:\n LDD 2,S\n SUBD 4,S\n CMPD 6,S\n LBHS memcpy\n PSHS Y,U\n LDD 10,S\n LDX 6,S\n LEAX D,X\n LDU 8,S\n LEAU D,U\n"
 " LSRA\n RORB\n TFR D,Y\n BCC .1\n LDA ,-U\n STA ,-X\n.1: LEAY ,Y\n BEQ .3\n.2: LDD ,--U\n STD ,--X\n LEAY -1,Y\n BNE .2\n"
 ".3: LDD 6,S\n PULS Y,U,PC\n", NULL},
{"memset:\n PSHS Y\n LDX 4,S\n LDD 8,S\n LSRA\n RORB\n TFR D,Y\n LDB 7,S\n BCC .1\n STB ,X+\n"
 ".1: TFR B,A\n LEAY ,Y\n BEQ .3\n.2: STD ,X++\n LEAY -1,Y\n BNE .2\n.3: LDD 4,S\n PULS Y,PC\n", NULL},
{"memcmp:\n PSHS Y,U\n LDX 6,S\n LDU 8,S\n LDY 10,S\n BEQ .2\n.1: LDB ,X+\n CMPB ,U+\n BNE .3\n LEAY -1,Y\n BNE .1\n"
 ".2: CLRA\n CLRB\n PULS Y,U,PC\n.3: CLRA\n SUBB -1,U\n SBCA #0\n PULS Y,U,PC\n", NULL},
{"strlen:\n LDX 2,S\n.1: LDB ,X+\n BNE .1\n TFR X,D\n SUBD 2,S\n SUBD #1\n RTS\n", NULL},
{"strcmp:\n PSHS U\n LDX 4,S\n LDU 6,S\n.1: LDB ,X+\n BEQ .2\n CMPB ,U+\n BEQ .1\n LEAU -1,U\n"
 ".2: CLRA\n SUBB ,U\n SBCA #0\n PULS U,PC\n", NULL},
{"strcpy:\n PSHS U\n LDX 4,S\n LDU 6,S\n.1: LDB ,U+\n STB ,X+\n BNE .1\n LDD 4,S\n PULS U,PC\n", NULL},
{"strncpy:\n PSHS Y,U\n LDX 6,S\n LDU 8,S\n LDY 10,S\n BEQ .3\n.1: LDB ,U+\n BNE .2\n LEAU -1,U\n"
 ".2: STB ,X+\n LEAY -1,Y\n BNE .1\n.3: LDD 6,S\n PULS Y,U,PC\n", NULL},
// ---- setjmp（S・U・Y・戻り番地）----
{"setjmp:\n_setjmp:\n LDX 2,S\n LDD ,S\n STD ,X\n STS 2,X\n STU 4,X\n STY 6,X\n CLRA\n CLRB\n RTS\n", NULL},
{"longjmp:\n LDX 2,S\n LDD 4,S\n BNE .1\n LDB #1\n.1: LDU 4,X\n LDY 6,X\n LDS 2,X\n LDX ,X\n STX ,S\n RTS\n", NULL},
// ---- 端末 ----
// B の 1 文字を出す
{"__m09_putb:\n.1: LDA __io_base\n BITA #2\n BEQ .1\n STB __io_base+1\n RTS\n",
 // 改行は CR にして I$WritLn（端末なら LF も出る）、ほかはそのまま I$Write
 "__m09_putb:\n PSHS B,Y\n TFR S,X\n LDY #1\n LDA #1\n CMPB #10\n BEQ .1\n OS9 #$8A\n PULS B,Y,PC\n"
 ".1: LDB #13\n STB ,X\n OS9 #$8C\n PULS B,Y,PC\n"},
// int __m09_errc(int c)。標準エラーへ 1 文字
{"__m09_errc:\n.1: LDA __io_base\n BITA #2\n BEQ .1\n LDD 2,S\n STB __io_base+2\n RTS\n",
 "__m09_errc:\n PSHS Y\n LEAX 5,S\n LDY #1\n LDA #2\n LDB ,X\n CMPB #10\n BEQ .1\n OS9 #$8A\n BRA .2\n"
 ".1: LDB #13\n STB ,X\n OS9 #$8C\n LDB #10\n STB 5,S\n.2: LDD 4,S\n PULS Y,PC\n"},
{"putchar:\n LDB 3,S\n LBSR __m09_putb\n LDB 3,S\n CLRA\n RTS\n", NULL},
{"puts:\n PSHS U\n LDU 4,S\n.1: LDB ,U+\n BEQ .2\n LBSR __m09_putb\n BRA .1\n.2: LDB #10\n LBSR __m09_putb\n"
 " CLRA\n CLRB\n PULS U,PC\n", NULL},
{"putint:\n LDD 2,S\n BPL __m09_putu\n LDB #'-'\n LBSR __m09_putb\n CLRA\n CLRB\n SUBD 2,S\n"
 "__m09_putu:\n LDX #10\n LBSR __m09_udiv\n PSHS X\n SUBD #0\n BEQ .2\n BSR __m09_putu\n"
 ".2: PULS D\n ADDB #'0'\n LBRA __m09_putb\n", NULL},
{"getchar:\n LBRA __m09_getc\n", NULL},
{"__m09_getc:\n.1: LDB __io_base\n BITB #5\n BEQ .1\n BITB #1\n BEQ .2\n LDB __io_base+1\n CLRA\n RTS\n"
 ".2: LDD #$FFFF\n RTS\n",
 // 1 行ずつ読む（端末では行の編集が効く）。CR は LF にして渡す
 "__m09_getc:\n LDD __m09_icnt\n BNE .1\n PSHS Y\n LEAX __m09_ibuf\n STX __m09_iptr\n LDY #128\n CLRA\n OS9 #$8B\n"
 " BCS .9\n TFR Y,D\n PULS Y\n SUBD #0\n BEQ .8\n"
 ".1: SUBD #1\n STD __m09_icnt\n LDX __m09_iptr\n LDB ,X+\n STX __m09_iptr\n CMPB #13\n BNE .2\n LDB #10\n.2: CLRA\n RTS\n"
 ".9: PULS Y\n.8: LDD #$FFFF\n RTS\n"},
// ---- 始まりと終わり ----
{"__m09_exit:\n STB __io_base+3\n TFR B,A\n SWI\n.1: BRA .1\n", "__m09_exit:\n OS9 #$06\n"},
{"exit:\n_exit:\n LDB 3,S\n LBRA __m09_exit\n", NULL},
{"abort:\n LDB #1\n LBRA __m09_exit\n", NULL},
// ---- 時刻（ミリ秒）----
{"__sgx_ms:\n LDX __io_base+4\n LDD __io_base+6\n RTS\n",
 "__sgx_ms:\n LEAS -6,S\n TFR S,X\n OS9 #$15\n LDX #60000\n PSHS X\n LDX #0\n PSHS X\n LDA 7,S\n LDB #60\n MUL\n"
 " ADDB 8,S\n ADCA #0\n LBSR __m09_mull\n PSHS D,X\n LDB 9,S\n CLRA\n LDX #1000\n LBSR __m09_mul\n ADDD ,S\n LDX 2,S\n"
 " BCC .1\n LEAX 1,X\n.1: LEAS 10,S\n RTS\n"},
// ---- ファイル（フラットには無い）----
{"__sgcc_f_open:\n__sgcc_f_read:\n__sgcc_f_write:\n__sgcc_f_close:\n__sgcc_f_remove:\n__sgcc_f_rename:\n"
 " LDD #$FFFF\n RTS\n", ""},
{"", "__sgcc_f_open:\n PSHS Y\n LDX 4,S\n LDA #1\n LDB 7,S\n BNE .1\n OS9 #$84\n BRA .2\n"
 ".1: LDD #$020B\n OS9 #$83\n.2: BCS .9\n TFR A,B\n CLRA\n PULS Y,PC\n.9: LDD #$FFFF\n PULS Y,PC\n"},
{"", "__sgcc_f_read:\n PSHS Y\n LDA 5,S\n LDX 6,S\n LDY 8,S\n OS9 #$89\n BCS .1\n TFR Y,D\n PULS Y,PC\n"
 ".1: CMPB #211\n BNE .9\n CLRA\n CLRB\n PULS Y,PC\n.9: LDD #$FFFF\n PULS Y,PC\n"},
{"", "__sgcc_f_write:\n PSHS Y\n LDA 5,S\n LDX 6,S\n LDY 8,S\n OS9 #$8A\n BCS .9\n TFR Y,D\n PULS Y,PC\n"
 ".9: LDD #$FFFF\n PULS Y,PC\n"},
{"", "__sgcc_f_close:\n LDA 3,S\n OS9 #$8F\n BCS .9\n CLRA\n CLRB\n RTS\n.9: LDD #$FFFF\n RTS\n"},
{"", "__sgcc_f_remove:\n LDX 2,S\n OS9 #$87\n BCS .9\n CLRA\n CLRB\n RTS\n.9: LDD #$FFFF\n RTS\n"},
// データ領域を n バイト上へ広げ、広げた分の先頭を返す（失敗は 0）
{"", "__sgcc_f_mem:\n PSHS Y\n CLRA\n CLRB\n OS9 #$07\n BCS .9\n PSHS Y\n ADDD 6,S\n BCS .8\n OS9 #$07\n BCS .8\n"
 " PULS D\n PULS Y,PC\n.8: LEAS 2,S\n.9: CLRA\n CLRB\n PULS Y,PC\n"},
// ---- 無いものの代わり ----
{"malloc:\ncalloc:\nrealloc:\n__sgcc_get_fpscr:\n CLRA\n CLRB\n__sgcc_set_fpscr:\nfree:\n RTS\n", NULL},
{"__sgx_read_file:\n__sgx_write_file:\nremove:\nrename:\n LDD #$FFFF\n RTS\n", NULL},
};
enum { M09_NRT = (int)(sizeof k_m09_rt / sizeof k_m09_rt[0]) };

// 起動。フラットは 0 番地の LBRA から、OS-9 は U = データの先頭、X = 引数の行で来る
static const char k_m09_start_flat[] =
    "_start:\n LDS #__stack_top\n CLRA\n TFR A,DP\n LDX #__bss_start\n"
    ".1: CMPX #__bss_end\n BHS .2\n CLR ,X+\n BRA .1\n.2: CLRA\n CLRB\n PSHS D\n PSHS D\n";
// __m09_init はリンカが作る表: 初期値の長さと中身、0 にする長さ、データの番地・コードの番地を足す場所の数と並び
static const char k_m09_start_os9[] =
    "_start:\n TFR X,D\n LEAX __m09_init,PCR\n PSHS U\n PSHS D\n PSHS X\n" // 表 @0、引数 @2、データ @4
    " LDY ,X++\n BEQ .2\n.1: LDA ,X+\n STA ,U+\n LEAY -1,Y\n BNE .1\n"
    ".2: LDY ,X++\n BEQ .4\n.3: CLR ,U+\n LEAY -1,Y\n BNE .3\n"
    ".4: LDU 4,S\n LDY ,X++\n BEQ .6\n.5: LDD ,X++\n LEAU D,U\n LDD ,U\n ADDD 4,S\n STD ,U\n LDU 4,S\n LEAY -1,Y\n BNE .5\n"
    ".6: LDY ,X++\n BEQ .8\n.7: LDD ,X++\n LEAU D,U\n LDD ,U\n ADDD ,S\n STD ,U\n LDU 4,S\n LEAY -1,Y\n BNE .7\n"
    ".8: TFR U,Y\n LEAS 2,S\n";

static const char *rt_text(const m09_ctx_t *c, int i) {
    return (c->os9 && k_m09_rt[i].os9) ? k_m09_rt[i].os9 : k_m09_rt[i].src;
}
static bool rt_has(const char *t, const char *name) { // t が「name:」を定義するか
    const size_t n = strlen(name);
    for (const char *p = t; (p = strstr(p, name)) != NULL; p++)
        if (p[n] == ':' && (p == t || p[-1] == '\n')) return true;
    return false;
}
static bool rt_listed(const char *const *need, int n, const char *s) {
    for (int i = 0; i < n; i++) if (strcmp(need[i], s) == 0) return true;
    return false;
}
static void rt_bss(m09_ctx_t *c, const char *name, uint32_t size, bool global) {
    const int s = m09_section(c, ".bss", false, true), k = m09_sym(c, name);
    if (c->syms[k].sec >= 0) return;
    m09_def(c, k, s, c->secs[s].bss, size, global, false);
    c->secs[s].bss += size;
}
static void m09_runtime(m09_ctx_t *c, bool args, const char *const *need, int n_need) {
    char buf[1200];
    bool done[M09_NRT] = {false};
    c->cur_sec = m09_section(c, ".text", true, false);
    snprintf(buf, sizeof buf, "%s LBSR %s\n LBRA __m09_exit\n", c->os9 ? k_m09_start_os9 : k_m09_start_flat,
             args ? "__sgcc_start_main" : "main");
    m09_assemble(c, buf, 0, true);
    m09_flush(c);
    for (int i = 0; i < n_need; i++) (void)m09_sym(c, need[i]);
    for (int k = 0; k < c->nsym && !c->diag->has_error; k++) { // 足りない名前を辿る（入れるたびに後ろへ増える）
        if (c->syms[k].sec >= 0) continue;
        for (int i = 0; i < M09_NRT; i++) {
            const char *const t = rt_text(c, i);
            if (done[i] || !rt_has(t, c->syms[k].name)) continue;
            done[i] = true;
            m09_assemble(c, t, 0, true);
            m09_flush(c);
            break;
        }
    }
    // 要ると言われていない名前（利用者が自分で定義しているかもしれない）は外に見せない
    for (int k = 0; k < c->nsym; k++)
        if (c->syms[k].sec >= 0 && strcmp(c->syms[k].name, "_start") != 0 && !rt_listed(need, n_need, c->syms[k].name))
            c->syms[k].global = false;
    static const struct { const char *n; uint32_t size; } k_bss[] = {
        {"errno", 2}, {"_sgcc_sig_tbl", 64}, {"__m09_icnt", 2}, {"__m09_iptr", 2}, {"__m09_ibuf", 128}};
    for (size_t i = 0; i < sizeof k_bss / sizeof k_bss[0]; i++)
        if (m09_find(c, k_bss[i].n) >= 0) rt_bss(c, k_bss[i].n, k_bss[i].size, rt_listed(need, n_need, k_bss[i].n));
}
