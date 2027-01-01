# SPEC_sgcc.md — sgnano 自前 C99 コンパイラ (`sgcc`) 仕様書

作成: 2026-12-14（ユーザー指示: 自前の C99 完全対応コンパイラ。初期ターゲットは Cortex-M33 のみだが、他ターゲットへ切り替えられる抽象化口を用意する）。
ライセンス: **MIT License**（本体リポジトリ `apps/sgcc/` に収録）。
【追記 2026-12-15】リンカースクリプト（`-T`、GNU ld 風サブセット）と `__attribute__((section("...")))` によるセクション配置を追加した。

---

## 1. 目標と設計原則

1. **ISO/IEC 9899:1999 (C99) 完全対応**を段階的に達成する。
2. **ターゲット非依存フロントエンド＋差し替え可能バックエンド (`sgcc_target_t`)**:
   - フロントエンド（プリプロセッサ・字句・構文・型・意味解析）はターゲット構造体のデータモデル（`ptr_size`, `long_size`, `char_is_unsigned`, `predef_macros` 等）のみを参照し、特定 CPU に依存しない。
   - 初期ターゲットは **`m33-sgx`**（ARM Cortex-M33 / ARMv8-M Mainline Thumb-2 → `.sgx` 実行ファイル直出力）。
   - 将来 `riscv32`, `x86_64`, `i386` 等を追加する際は `target_<arch>.c` を実装して `sgcc_target_register()` で登録するだけで `--target=<name>` により切り替えられる。
3. **実機セルフ完結**:
   - `sgcc.sgx` は RP2350B（PSRAM 8 MB）上で動作し、アセンブラ・リンカ等の外部ツールなしで C ソースから直接 `.sgx` 実行ファイルを生成できる。
   - ホスト PC 上でも同一ソースを `gcc` でビルドでき、単体試験（ASan/UBSan）およびクロスコンパイルに使える。

---

## 2. アーキテクチャ

```
  C ソース (.c / .h)
        │
        ▼
  [1] sgcc_pp.c      プリプロセッサ (#include, #define, #if/#elif, #, ##, 可変引数マクロ)
        │
        ▼
  [2] sgcc_lex.c     C99 字句解析器 (トークン列、行・ファイル位置情報)
        │
        ▼
  [3] sgcc_type.c    C99 型システム (スカラ・複合型・修飾子・配列・関数・typedef・暗黙変換)
  [4] sgcc_parse.c   再帰下降パーサ → 型付き AST + 記号表 (sgcc_unit_t)
        │
        ▼
  [5] sgcc_target.c  ターゲット抽象化レジストリ (sgcc_target_t)
        ├── target_m33.c   ARM Cortex-M33 Thumb-2 コード生成 + リテラルプール + .sgx 直出力
        ├── target_x86.c   Intel 8086/186/286 コード生成 + DOS .COM 直出力
        ├── target_6502.c  MOS 6502/65C02 コード生成 + CP/M-65 再配置可能 .COM 直出力
        ├── target_z80.c   Zilog Z80 コード生成 + CP/M-80 .COM 直出力
        ├── target_68000.c Motorola 68000 コード生成 + 固定ベクタ表付きフラットイメージ直出力
        ├── sgcc_link.c    リンカースクリプト解析 + セクション配置（全ターゲット共通）
        └── (将来) target_riscv32.c / target_65816.c / ...
```

### 2.1 ターゲット抽象化口 (`sgcc_target_t`)

| フィールド | 役割 | `m33-sgx` の値 |
|---|---|---|
| `name` | `--target=` で指定する識別子 | `"m33-sgx"` |
| `desc` | `--list-targets` 表示用説明 | `"ARM Cortex-M33 (Thumb-2) -> SGX"` |
| `ptr_size` / `ptr_align` | ポインタのサイズと整列 | `4` / `4` |
| `long_size` / `long_align` | `long` のサイズと整列 | `4` / `4` |
| `double_align` | `double` の整列 | `8` (AAPCS) |
| `is_little_endian` | エンディアン | `true` |
| `char_is_unsigned` | 素の `char` の符号性 | `true` (ARM AAPCS) |
| `predef_macros` | ターゲット固有の定義済みマクロ | `__arm__`, `__thumb__`, `__thumb2__`, `__sgnano__` |
| `emit_file` | AST → 実行ファイル / オブジェクト出力 | `m33_emit_sgx()` |
| `emit_asm` | AST → アセンブリテキスト出力 (`-S`、任意) | 将来拡張 / NULL 可 |

### 2.2 `m33-sgx` バイナリレイアウト

- `sgx_header_t` (84 bytes, `magic=0x31584753`, `abi_major=5`, `abi_minor=43`, `link_base=0`)
- スタートアップスタブ (`_sgcc_start`): `r0=api, r1=argc, r2=argv` を受け、グローバル `__sgx_api` に保存して `main(argc, argv)` を呼び出し、戻り値を返却。
- `.text`（Thumb-2 機械語 + 関数末尾リテラルプール）
- `.rodata`（文字列リテラル・定数）
- `.data`（初期値ありグローバル変数）
- `.bss`（初期値なしグローバル変数、ファイルには含めず `header.bss_size` に記録）
- 末尾: `reloc_count` 個の `uint32_t` 再配置オフセット表（絶対アドレスの 32-bit 語位置のみ記録、`MOVW/MOVT` 絶対再配置は使わない）

---

## 3. C99 完全対応ロードマップ

| 段 | 目標 | 主な機能範囲 |
|---|---|---|
| **Phase 1** | **垂直スライス & 実機実行** | ターゲット口 (`sgcc_target_t`)、基本プリプロセッサ (`#define`, `#ifdef`, `#include`)、整数・ポインタ・配列・関数・制御文 (`if`/`while`/`for`/`do`/`return`/`break`/`continue`)、M33 Thumb-2 コード生成、`.sgx` 直出力、実機でのコンパイル＆実行 |
| **Phase 2** | **完全な式・文・型** | `struct` / `union` / `enum` / `typedef`、ビットフィールド、`switch`/`case`/`default`/`goto`/ラベル、複合代入 (`+=` 等)、`++`/`--`、`sizeof`、キャスト、64-bit 整数 (`long long`)、符号なし演算・シフト、可変長引数 (`...`) |
| **Phase 3** | **C99 プリプロセッサ完全対応** | 関数形式マクロ、可変引数マクロ (`__VA_ARGS__`)、文字列化 `#`、トークン連結 `##`、`#if`/`#elif` 定数式評価 (`defined()`), `#undef`, `#error`, `#pragma`, `__LINE__`/`__FILE__`/`__DATE__`/`__TIME__` |
| **Phase 4** | **浮動小数点 & C99 固有機能** | `float` / `double` (Cortex-M33 FPv5-SP / softfp)、複合リテラル `(T){...}`、指示初期化子 (`.x = 1`, `[2] = 3`)、混合宣言と文、`for (int i = ...)`、`_Bool`、`inline`、`restrict`、VLA (可変長配列)、フレキシブル配列メンバ |
| **Phase 5** | **C99 標準ヘッダ & ランタイム** | 実機用最小標準ヘッダ (`<stdint.h>`, `<stdbool.h>`, `<stddef.h>`, `<stdarg.h>`, `<limits.h>`, `<string.h>`, `<stdio.h>`, `<stdlib.h>`, `<ctype.h>`, `<math.h>`) と `sgx_api` ブリッジランタイム、複数ファイルリンク |
| **Phase 6** | **準拠試験 & セルフホスト** | C99 準拠テストスイート拡充、実機上での実アプリコンパイル、および `sgcc` 自身のセルフコンパイル検証 |

---

## 4. 状態の表

| 日付 | 段 | 結果 |
|---|---|---|
| 2026-12-14 | 仕様策定 | `SPEC_sgcc.md` 作成、Phase 1 実装着手 |
| 2026-12-14 | Phase 1 | ターゲット抽象化口 (`sgcc_target_t`) + 基本プリプロセッサ + C99 字句/型/パーサ + Cortex-M33 Thumb-2 バックエンド & `.sgx` 直出力実装。`test_sgcc`: 15 OK / 0 NG (ASan+UBSan+objdump)、`cppcheck`: 0 件、`sgcc.sgx`: 45,528 B。**RP2350B 実機上で `make` → `sgcc` → 生成 `hello.sgx` (`fib(10)=55`, `sum5=15`) のネイティブ実行・code 0 を確認済み！** |
| 2026-12-14 | 評価基盤 | `build_tools/c-testsuite`（220 本）＋`scripts/eval_c_testsuite.py` 導入。Phase 1 ベースライン: **COMPILED 73 / 220 (33.2%)**, **CRASH/UB 0 / 220**。先頭 10 本（`00001.c`〜`00011.c`）を RP2350B 実機上で `sgcc` コンパイル＆ネイティブ実行し **10 / 10 PASS** を確認 |
| 2026-12-14 | Phase 2 | `struct`/`union`/`enum`/`typedef`・`switch`/`case`/`default`・`goto`/ラベル・明示キャスト・関数ポインタ呼び出し・配列/構造体初期化子・定数式評価・ブロック内関数プロトタイプ対応。`c-testsuite`: **121 / 220 (55.0%, +48)**、CRASH/UB 0。`test_sgcc`: 25 OK / 0 NG、`cppcheck`: 0 件、`sgcc.sgx`: 55,008 B。新規通過 10 本（`00010`〜`00087`）を RP2350B 実機コンパイル＆実行し **10 / 10 PASS** |
| 2026-12-14 | Phase 3 | C99 プリプロセッサ完全対応（関数マクロ・可変引数 `__VA_ARGS__`・`#`/`##`・`#if`/`#elif` 定数式評価・行継続・`__LINE__`/`__FILE__`）＋内蔵標準ヘッダ 10 本＋`printf`/`malloc`/`calloc`/`free`/`exit`/`abort`/`strlen`/`strcmp`/`strcpy`/`memcpy`/`memset`/`memcmp` ランタイム。`c-testsuite`: **183 / 220 (83.2%, +62)**、CRASH/UB 0。`test_sgcc`: 35 OK / 0 NG、`cppcheck`: 0 件、`sgcc.sgx`: 69,168 B。RP2350B 実機で `phase3.c` (`printf`+`malloc`+`strlen`+`#`/`##`) コンパイル＆実行 **PASS (`ver=3 val=42 s=hello_macro len=11`, code 0)** |
| 2026-12-14 | Phase 4 | `float`/`double`（Cortex-M33 FPv5-SP FPU `VADD`/`VSUB`/`VMUL`/`VDIV`/`VNEG`/`VCMP`+`VMRS`/`VCVT`/`VABS`）＋匿名 `struct`/`union`（入れ子対応）＋複合リテラル `(T){...}`＋配列指定初期化 `[i]=v`＋GCC 文式 `({ ... })`＋8進エスケープ＋`#line`＋配列修飾子 `[const/static/volatile/restrict/*]`＋カンマ区切り関数プロトタイプ＋`<math.h>`/`<wchar.h>`＋`sprintf`/`strncpy`/`fabs`/`__builtin_expect` ランタイム。`c-testsuite`: **208 / 220 (94.5%, +25)**、CRASH/UB 0。`test_sgcc`: **53 OK / 0 NG**（FPU 8 命令逆アセンブル検証含む）、`cppcheck`: 0 件、`sgcc.sgx`: 91,192 B。RP2350B 実機で `phase4.c`（`P4_PASS d=-9 buf=ok=42`, code 0）＋新規通過 `c-testsuite` 11 本（`00046`〜`00214`）コンパイル＆ネイティブ実行 **全件 code 0**（`00115.c` は実機コンパイルのみ確認、実行未確認） |
| 2026-12-14 | Phase 5 | **`c-testsuite` 全 220 本完全制覇 (`220 / 220 = 100.0%`, ERROR 0, CRASH/UB 0)**。`__attribute__((...))`、C11 `_Generic`、関数ポインタ返却関数定義、C99 VLA、マクロ再スキャン (`CAT(A,B)(x)`)・空引数 `##`、括弧付き複合リテラル・ブレース省略フラット初期化・範囲指定 `[lo ... hi]`・連鎖指定 `.a.j`・`wchar_t[] = L"..."`、実ファイル I/O (`fopen`/`fread`/`fwrite`/`fgetc`/`getc`/`fgets`/`fclose` via `sgx->read_file`/`write_file`)、`fprintf`/`stdin`/`stdout`/`stderr`、`strcat`/`strncmp`/`strchr`/`strrchr`、`sin`/`cos`。`test_sgcc`: **63 OK / 0 NG**、`cppcheck`: 0 件、`sgcc.sgx`: 98,224 B。RP2350B 実機で `phase5.c`（`P5_PASS xy=42 s=sgnano g=20`）＋`c-testsuite` 10 本（`00124`〜`00219`, `00187.c` の実機ファイル I/O 含む）コンパイル＆ネイティブ実行 **11 / 11 PASS（全件 code 0）** |
| 2026-12-14 | 標準ヘッダ拡充 | C99 標準ヘッダを **12 本 → 19 / 24 本**へ拡充（新規 7 本: `<errno.h>`, `<float.h>`, `<inttypes.h>`, `<time.h>`, `<signal.h>`, `<setjmp.h>`, `<iso646.h>`）。既存 8 本も大幅拡充（`snprintf`, 8B ヘッダ付き `realloc`, `qsort`/`bsearch`/`strtol`/`atoi`/`rand`, `memmove`/`memchr`/`strstr`/`strdup`, ハードウェア `VSQRT.F32` の `sqrt`/`floor`/`ceil`/`fmod`/`exp`/`log`/`pow`/`tan`/`atan2`/`asin`/`acos`, `fseek`/`ftell`/`fputs`/`fputc`/`fflush`/`remove`/`rename`, `NDEBUG` 切替, `va_copy`）。実機で発覚した `ND_ASSIGN` の `setjmp` スタック上書き不具合を `rhs` 先評価で修正。`c-testsuite`: **220 / 220 (100.0%)**、`test_sgcc`: **74 OK / 0 NG**、`cppcheck`: 0 件、`sgcc.sgx`: 112,224 B。RP2350B 実機で 19 ヘッダ全インクルード総合テスト `stdhdr.c` コンパイル＆実行 **PASS (`STDHDR_PASS jr=77 sq=5 t=35321`, code 0)** |
| 2026-12-14 | C99 全 24 ヘッダ＆Unicode 識別子 | 残る C99 標準ヘッダ 5 本（`<locale.h>`, `<fenv.h>` [Cortex-M33 実 FPSCR `VMRS`/`VMSR`], `<wctype.h>`, `<complex.h>`, `<tgmath.h>`）＋`<wchar.h>` 拡充（UTF-8 ⇔ Unicode `mbrtowc`/`wcrtomb` 等）を実装し **C99 標準ヘッダ 24 / 24 本（100%）コンプリート**。さらに **C99 UTF-8 Unicode 識別子**（漢字・ひらがな・カタカナ・ハングル・ギリシャ文字等、全角空白 `U+3000` 等の非識別子文字は除外）に対応。`test_sgcc`: **97 OK / 0 NG**、`c-testsuite`: **220 / 220 (100.0%)**、`cppcheck`: 0 件、`sgcc.sgx`: 121,880 B。RP2350B 実機で `all24.c`（`ALL24_PASS wc=0x3042 mag=5`, code 0）＆ `unicode_id.c`（`UTF8_ID_PASS 42 15`, code 0）コンパイル＆実行 **2 / 2 PASS** |
| 2026-12-15 | DCP double 第 1〜3 段・数学表・大きな関数 | `double` を **IEEE 754 binary64（8 バイト、整列 8）** にし、演算をファームの倍精度の表（`api->double_funcs`、RP2350 DCP の版）へ（`r0:r1`、AAPCS の 2 語の置き場、`va_arg(double)` は 8 バイト境界）。第 2 段として `<math.h>` の sqrt/sin/cos/tan/exp/log/pow/atan2 など 33 本を表の 23〜55 番へのスタブにし、`float` 版はマクロ、定数は binary64。**利用者が書いた可変長関数**は可変長の部分をスタックへ 8 バイトずつ積む（`__sgcc_va_start`）。第 3 段として **`long long`/`unsigned long long` を 64 ビット化**（r0:r1、加減乗・ビット・比較はインライン、シフトと除算・余りは `__sgcc_{shl,lsr,asr,udiv,sdiv}64`、`double` との変換は表の L2D/UL2D/D2LZ/D2ULZ、`printf("%lld")` 対応）。あわせて大きな関数でリテラルプールが 4KB を超えると `LDR.W [pc,#imm12]` が切り詰められる不具合を直し（`emit_load_sym_addr` をその場の `.word`＋`B.W` に）、`common_ty` の 8 バイト unsigned とグローバル定数式の 64 ビットシフトを修正。`test_sgcc`: **140 OK / 0 NG**、`c-testsuite`: **220 / 220**、`cppcheck`: 0 件、`sgcc.sgx`: 134,484 B。実機で `math_dcp.c`・`varargs_dcp.c`・`ll64.c`・`ll64_ops.c` が PASS（`DCP_PASS`/`MATH_PASS`/`VAR_PASS`/`LL_PASS`/`LL2_PASS`） |
| 2026-12-15 | x86（8086/186/286、DOS .COM） | `--target=x86` と **`--cpu=8086|186|286`**、**`--fpu=none|8087|287`** を追加。16 ビットの小さなモデル（CS=DS=ES=SS、near 16 ビットポインタ、`int` 16 ビット、`long` 32 ビット）で DOS `.COM` を直接出力する。関数は引数を右から左へスタックへ積み、呼ぶ側が片づける。ランタイム（`puts`/`putint`/`printf` の整数・文字列、`str*`/`mem*`、`exit`）を 8086 の命令だけで書き、`apps/sgcc/x86_runtime.s` から `target_x86_rt.inc` に埋めている。32 ビットの除算・余り・シフトは `udiv32`/`sdiv32`/`shl32`/`lsr32`/`asr32`。FPU があるときは x87 で `float`/`double` の四則・比較・変換を生成し、ないときは浮動小数点をエラーにする。186 以降では即値シフトなどを使う。`test_sgcc`: **155 OK / 0 NG**、`c-testsuite`: **220 / 220**、`cppcheck`: 0 件、pcemu/FreeDOS 結合試験 `test_sgcc_x86`: **4 OK / 0 NG**（`X86_OK`・`FPU_OK`）。未対応: `long long` のコード生成、`printf` の `%f`、`malloc`/ファイル I/O、構造体の値渡し・戻り値、`argc`/`argv`、DOS EXE/NE/PE |
| 2026-12-15 | 6502 / 65C02（CP/M-65 再配置可能 .COM） | `--target=6502`（別名 `cpm65`）と **`--cpu=6502|65c02`** を追加。`char` 8・`int` 16・`long` 32・ポインタ 16 ビット、リトルエンディアン、`char` は符号なし。7 バイトの頭（ZP 使用 32 バイト、TPA ページ数、再配置表の位置、`4C 00 00`）＋コード/データ＋1024 バイトのソフトウェアスタック＋ ZP 用と絶対番地の上位バイト用の 2 本の 4 ビット再配置表を出力する。式はゼロページの作業場、局所変数と引数はソフトウェアスタック、途中の値はハードウェアスタックに置く。引数は右から左へ積んで呼ぶ側が片づける。65C02 では `STZ` を使い、6502 では NMOS 命令だけを使う。65816/65C816 は未対応エラー（将来対応）。浮動小数点・`long long`・構造体/共用体の引数と戻り値・可変長引数はエラー。`putchar`/`puts`/`putint`/`strlen`/`strcmp`/`strcpy`/`strncpy`/`memcpy`/`memset`/`memcmp`/`exit` を内蔵。ホストの模擬 CP/M-65 ローダー `scripts/host_cpu/run_cpm65.c`（再配置・BDOS・RTS 戻り）と `scripts/test_sgcc_6502.py`: **88 OK / 0 NG**、`test_sgcc`: **155 OK / 0 NG**、`test_sgcc_x86`: **4 OK / 0 NG**、`cppcheck`: 0 件。実機 RP2350B の `sgcc`（187,308 B）で 6502/65c02 の `.COM` を作り、ホスト生成物と SHA-256 が一致、`cpuguess` が `6502` と判定。未対応: `argc`/`argv`、`printf` などの可変長・ファイル I/O、構造体の値渡しと戻り値、浮動小数点、`long long`、65816 |
| 2026-12-15 | Z80（CP/M-80 .COM） | `--target=z80`（別名 `cpm80`・`cpm-z80`・`cpm80-z80`）と `--cpu=z80` を追加。`char` 8・`int` 16・`long` 32・ポインタ 16 ビット、リトルエンディアン、`char` は符号なし。0x0100 の `JP __start`、0x0103〜0x0122 の 32 バイト作業場、コード・データ、ソフトウェアスタック 1024 バイト、ハードウェアスタック 1024 バイトを出力する。式は作業場、局所変数と引数はソフトウェアスタック、途中の値はハードウェアスタックに置く。引数は右から左へ積んで呼ぶ側が片づけ、戻り値は `ZP_RES` に残す。比較は `__z80_cmp`、16/32 ビットの乗除算・シフトはランタイム補助。浮動小数点・`long long`・構造体/共用体の引数と戻り値・可変長引数はエラー。`putchar`/`puts`/`putint`/`strlen`/`strcmp`/`strcpy`/`strncpy`/`memcpy`/`memset`/`memcmp`/`exit` を内蔵。ホストの模擬 CP/M-80 ランナー `scripts/host_cpu/run_cpm80.c`（0x0100 読み込み・`CALL 5` の BDOS 2/9/0）と `scripts/test_sgcc_z80.py`: **38 OK / 0 NG**、`test_sgcc`: 155 OK、`test_sgcc_x86`: 4 OK、`test_sgcc_6502`: 88 OK、`test_make`: 10 OK、`test_comrun`: 14 OK、`cppcheck`: 0 件。ファームの `sgcc.sgx` は 218,824 B。未確認: 実機 RP2350B での Z80 `.COM` 生成と、実機/`comrun` の Z80 モードでの実行。未対応: `argc`/`argv`、可変長・ファイル I/O、構造体の値渡しと戻り値、浮動小数点、`long long`、Z180、CP/M-80 BDOS の全機能 |
| 2026-12-15 | リンカースクリプト（`-T`）とセクション配置 | `apps/sgcc/sgcc_link.{h,c}` に GNU ld 風のサブセット（`ENTRY`/`MEMORY`/`SECTIONS`/`> region`/`AT(expr)`/`AT> region`/`(NOLOAD)`/`/DISCARD/`/`KEEP`/`PROVIDE`/`ALIGN`/`FILL`、`ORIGIN`/`LENGTH`/`ADDR`/`LOADADDR`/`SIZEOF`/`DEFINED`/`ABSOLUTE` と式）を実装し、`-T <script>` / `--linker-script` を追加。`__attribute__((section("...")))` を関数・グローバル変数に付けられるようにした（既定入力セクション: `.text`/`.rodata`/`.data`/`.bss`）。M33（SGX のヘッダ・再配置表・.bss 末尾制約、`ENTRY(_sgcc_start)`）・Z80（CP/M-80 固定ヘッダ 0x0100..0x0122 と 16 ビット連続 `.COM`）・6502/65C02（CP/M-65 固定先頭 7 バイト＋起動コード、再配置表の作り直し）・x86（DOS `.COM` の 0x0100 起動、bss クリア即値の再パッチ）に対応。共通エンジンは VMA/LMA 分離・複数 MEMORY を持ち、将来のベアメタル向けにも使える。単体 `scripts/host_sgcc/test_link_unit.c` 26 OK、統合 `scripts/test_sgcc_link.py` **43 OK / 0 NG**（M33 ヘッダ/再配置、Z80/6502 はホスト CP/M ランナーで実行、x86 は配置検査、エラー検査）、`scripts/test_sgcc_x86.py` **6 OK / 0 NG**（pcemu/FreeDOS でリンク済み `.COM` 実行 `LINKX86_OK 18 9029`）。`test_sgcc` 155・`test_sgcc_z80` 38・`test_sgcc_6502` 88 維持、`cppcheck --enable=warning` 0 件。未確認: 実機 RP2350B での `-T` 生成物実行・ファーム版 sgcc のサイズ。未対応: BYTE/SHORT/LONG/QUAD・OVERLAY・アーカイブ/複数オブジェクト入力・孤児セクション自動配置・前方 `SIZEOF`。詳細は `docs/notes/sgcc_link.md` |

| 2026-12-15 | 68000（フラットイメージ＋固定ベクタ表） | `--target=68000`（別名 `m68k`・`mc68000`・`68k`・`m68000`）と `--cpu=68000`（別名あり、`68008`/`68010`〜`68060`/`cpu32` は将来対応エラー）を追加。`char` 8（符号なし）・`short` 16・`int` 32・`long` 32・ポインタ 32 ビット、整列 1/2/2、ビッグエンディアン。出力は 0 番地の固定ベクタ表（0=初期 SSP `0x000FF000`、4=初期 PC、0xBC=`TRAP #15`）＋0x0100 以降のコード/rodata/data のフラットイメージ。`.bss` は起動コードが 0 で埋める。式は `D0`、左辺はスタック、局所変数は `A6` の負オフセット、引数は右から左へ 4 バイトずつ積んで呼ぶ側が片づけ、戻り値は `D0`。乗除算は `__m68k_mul32`/`__m68k_udiv32`/`__m68k_sdiv32`、比較は `CMP.L`＋`Scc`。`putchar`/`puts`（CR LF）・`putint`（符号付き 32 ビット 10 進）・`strlen`/`strcmp`/`strcpy`/`strncpy`/`memcpy`/`memset`/`memcmp`/`exit`/`abort` を内蔵し、文字出力/終了は `TRAP #15`（D0=0 終了/D1=状態、D0=1 文字出力/D1=文字）。`sgcc_parse.c` のグローバル初期化データをターゲットのエンディアンに合わせた。`-T` とセクション属性にも対応（ベクタ表 0x0000..0x00FF 固定、断片は 0x0100 以上、VMA==LMA、`.bss` 非重複、`ENTRY` でベクタ 4、`__stack_top` でベクタ 0）。ホスト試験 `scripts/test_sgcc_68000.py` **48 OK / 0 NG**（big-endian・32 ビット演算・文字列関数・エラー検査）、`scripts/test_sgcc_link.py` **56 OK / 0 NG**（68000 高低 2 領域リンク実行 `LINK68_OK` 含む）、既存 `test_sgcc` 155・x86 6・6502 88・z80 38・make 10・comrun 18 維持。`cppcheck --enable=warning` 0、ファーム `sgcc.sgx` **292,544 B**（再配置 1,988）。未対応: 浮動小数点・`long long`・可変長・構造体の値渡しと戻り値・`argc`/`argv`（0/NULL）・`printf`/`malloc` 実体/ファイル I/O・68010 以降。未確認: 実機 RP2350B での生成と実行、OS-9/CP/M-68K/Human68K 形式での実行。詳細は `docs/notes/sgcc_68000.md` |
| 2026-12-16 | 68000 出力形式と共通ベンチマーク | `--target=68000-human`（Human68k `.X`、既定 `.x`）・`--target=68000-cpm`（CP/M-68K `.68K`、既定 `.68k`）・`--target=68000-os9`（OS-9/68K モジュール、既定 `.os9`）を追加。フレームポインタを `A5` に移し、Human68k は F-line `_PUTCHAR`/`_EXIT2`、CP/M-68K は `TRAP #2` BDOS 2/0、OS-9 は `TRAP #0` `I$Write`/`F$Exit`。OS-9 は位置独立（PC 相対呼び出し・`d16(A6)` データ参照・`M$IData`/`M$IRef`）、Human68k/CP/M-68K は再配置表付き。`scripts/test_sgcc_68000.py` **89 OK / 0 NG**、`scripts/test_crossbench.py` **61 OK / 0 NG**（x86/6502/Z80/68000 共通のテキスト・グラフィック版ベンチマーク、グラフィックは sgnano 専用 `gfx_*` ブリッジと `<gfx.h>`）。`-T` はフラット専用。未対応: 浮動小数点・`long long`・可変長・構造体の値渡しと戻り値・`argc`/`argv`・68010 以降、実物 OS エミュレータでの確認 |
| 2026-12-16 | インラインアセンブラと Z80 ネイティブ展開 | `asm("...")` / `__asm__("...")`（`volatile` 可）を 6502/65C02・Z80・x86(8086/186/286)・68000・M33(Thumb-2/FPv5-SP) で実装。6502/65C02 は sgas 6502 命令表、Z80 は sgas z80asm 相当、x86 は 8086 基本命令＋188/186 限定シフトの拒否、68000 は sgas m68kasm エンコーダ（OS-9 PIC は絶対参照を明示エラー）、M33 は Thumb-2＋FPU＋コプロセッサ＋MRS/MSR/CPS/SVC/バリア等と `.byte/.word/.ascii/.align/.equ`・数値ローカルラベル。拡張オペランド（`: ...`）は未対応エラー。Z80 の soft runtime は `sgcc_soft_vm.c` のコンパイル時バイトコード IR を `target_z80_vm.inc` でネイティブ命令へ展開する方式に変更（実行時解釈器なし、旧解釈器ソースは削除）。6502 の同経路は未接続で通常の C としてコンパイル中。試験: `test_sgcc` **200 OK / 0 NG**、`test_sgcc_6502` **125 OK / 0 NG**、`test_sgcc_z80` **47 OK / 0 NG**、`test_sgcc_68000` **105 OK / 0 NG**、`test_sgcc_x86` **12 OK / 0 NG**、`test_sgcc_link` **56 OK / 0 NG**、`test_comrun` **41 OK / 0 NG**。未確認: 実機 RP2350B での新機能。未着手: 6502 ネイティブ展開、ELF オブジェクト出力・リンク・逆アセンブリ・マップ |
| 2026-12-16 | 6502 ネイティブ展開 | 6502/65C02 の soft runtime を Z80 と同じコンパイル時バイトコード IR（`sgcc_soft_vm.c`）から `target_6502_vm.inc` でネイティブ 6502 命令へ展開する方式に変更（実行時解釈器なし）。評価スタックは ZP 26..27 が指す BSS の 512 B（4 バイト値）、関数フレームは `__sgcc_vm_bss`、間接ジャンプは `__sgcc_vm_jmpvec`。通常の C 呼び出しは説明代置き＋`__sgcc_vm_enter` が引数を VM 評価スタックへ変換し、戻り値は `ZP_RES` へ写す。`__sgcc_ll_*` の VM 呼び出しは通常のソフトウェアスタック渡しに変更。スタック操作・ポインタ load/store の共有ヘルパー、`STORE*`/`LSTORE*`+`DROP` 融合、後続に応じた `ZEXT16`/`SEXT16` 省略で縮小。`scripts/test_sgcc_6502.py` **161 OK / 0 NG**（ASan+UBSan、double/`long long`/複素数の実行を含む）、`test_sgcc_link` **56 OK / 0 NG**、`test_comrun` **41 OK / 0 NG**。ホスト実行の大きさは p16_ldouble 48,405 B・p04_float 55,634 B（既知の 16 ビット unsigned・FLT_EVAL_METHOD 差 2 行のみ）・p15_complex 63,020 B で TPA 上限 64,768 B 内（p15/p16 は期待出力と一致）。未確認: 実機 RP2350B でのコンパイル・実行。未着手: ELF オブジェクト出力・複数オブジェクトのリンク・逆アセンブリ・マップファイル |
| 2026-12-16 | 6502 の ELF オブジェクト・複数オブジェクトリンク・逆アセンブリ・マップ | `--target=6502 -c a.c -o a.o`（省略時 `a.o`）で ELF32 リトルエンディアン ET_REL（`e_machine=0x6502`、`e_flags` 下位 1 ビット=65C02）を出力。セクションは `.text.startup`（`main` のあるファイルのみ）・`.text`・`.rodata`・`.data`・`.bss`、`.rela.<sec>`、`.symtab`/`.strtab`/`.shstrtab`。システムの `<elf.h>` を使わず `sgcc_link.c` に ELF32 の書き出し・読み込み・6502 リンク・逆アセンブラを実装。再配置型は `R_6502_ABS16/ABS_LO/ABS_HI/BR8/ZP`（RELA）。リンク時に未定義シンボルから必要な実行時（base/math/stdio）だけを 1 ELF オブジェクトにして取り込み（`sgcc_unit_t.reach_roots`）、`__sgcc_ll_*` のオブジェクト内呼び出しは通常のソフトウェアスタック渡しにした。複数 `.o` または `.c` を CP/M-65 再配置可能 `.COM` にリンク（strong 重複・未定義エラー、weak 採用、local はオブジェクト内）。`-d`/`--disasm` で個別 `.o`（ラベル・再配置シンボル付き）と全体 `.COM` を逆アセンブル、`--disasm-out` でリンク時のシンボル付き全体逆アセンブリ、`-Map`/`--map` でセクション・シンボルのマップを出力。`sgcc_soft_prepare` は浮動小数点型なしでも `printf` 等があれば実行時を足し、整数 `printf` の単一ファイルも動く。試験: `scripts/test_sgcc_6502.py` **255 OK / 0 NG**、`scripts/test_sgcc_link.py` **56 OK / 0 NG**、`ninja -C build sgcc` 成功（sgcc.sgx 599,392 B）。未確認: 実機 RP2350B での `-c`・リンク・逆アセンブリ・マップ。未対応: 6502/65C02 以外の `-c`/ELF リンク、オブジェクトリンクの `-T` |
| 2026-12-17 | 6502 以外の ELF オブジェクト出力（`-c`） | `m33-sgx`・`x86`・`z80`・`68000`（`68000-human`/`68000-cpm`/`68000-os9` の 4 形式）でも `-c` が ELF32 ET_REL を出力するようになった（6502/65C02 は従来どおり）。`sgcc_elf_module_new` にエンディアン引数を足し、ELF32 writer を MSB 対応にした（読み込みはまだ LSB のみ）。機械・フラグ・再配置: M33 = `EM_ARM`(40)/`0x05000000`、`R_ARM_ABS32`(2)/`R_ARM_THM_CALL`(10)/`R_ARM_THM_JUMP24`(30)/`R_ARM_THM_JUMP19`(51)、Thumb FUNC シンボルは最下位ビット 1、`main` のあるオブジェクトだけ起動コード、実行時と組み込み BSS は各オブジェクトに LOCAL。x86 = `EM_386`(3)/`cpu|(fpu<<8)`、`R_386_16`(20)/`R_386_PC16`(21)、PC16 は rel16 欄（命令+1）に置き addend -2、実行時と標準 BSS は各オブジェクトに LOCAL。Z80 = `EM_Z80`(220)/`0`、`R_Z80_16`(2)・`R_Z80_8`(1)（上位/相対は独自 0x80/0x81）、固定先頭は出さず `main` のあるオブジェクトだけ起動コード、`__bdos`=5 は ABS、soft runtime は未取り込み。68000 = `EM_68K`(4)/`0`、MSB、`R_68K_32`(1)/`R_68K_PC16`(5)、起動コードなし、未リンクの `__bss_start`/`__bss_end` は ABS にしない。`-c` 以外のオブジェクト経路（リンク・`-Map`・`--disasm-out`・`-d`）はまだ 6502/65C02 のみで、他ターゲットは明示エラー。試験: `test_sgcc` 217 OK / 0 NG、`test_sgcc_z80` 62 OK / 0 NG、`test_sgcc_68000` 148 OK / 0 NG、`test_sgcc_x86` 27 OK / 0 NG、`test_sgcc_6502` 255 OK / 0 NG、`test_sgcc_link` 56 OK / 0 NG、`ninja -C build sgcc` 成功（`sgcc.sgx` 609,488 B）。未確認: 実機 RP2350B での新ターゲット `-c`。未対応: 6502 以外のオブジェクトリンク・逆アセンブリ・マップ、ビッグエンディアン ELF の読み込み |
| 2026-12-17 | 実機確認と ELF 整列隙間の修正 | 新 `sgcc.sgx`（像 609,520 B・再配置 5,902、ファイル 633,128 B）を実機 RP2350B の `A:/sgcctest_new/` へ送り、`6502`・`z80`・`68000` 4 形式・`m33-sgx`・`x86` の 8 ターゲットと `m33-sgx` ライブラリの計 9 オブジェクトを `-c` で生成（すべて code 0）。取り出した 9 個はホスト `gcc -m32` の sgcc 生成物とバイト単位で一致（9 / 9）。比較中に見つけた ELF セクション整列隙間の未初期化バイトを `sgcc_elf_module_reserve` で 0 埋めするよう修正し、`test_sgcc_z80.py` に隙間 0 の検査を追加。試験: `test_sgcc` 217 OK / 0 NG、`test_sgcc_z80` 63 OK / 0 NG、`test_sgcc_68000` 148 OK / 0 NG、`test_sgcc_x86` 27 OK / 0 NG、`test_sgcc_6502` 255 OK / 0 NG、`test_sgcc_link` 56 OK / 0 NG。`A:/sgcctest_new/` を削除しファイラーを `A:/` ルートへ戻した。`S:/bin/sgcc.sgx` は未更新。未確認・残りは前の行と同じ |
| 2026-12-17 | 6502 以外のオブジェクトリンク・`-T`・`-Map`・`-d`・`--disasm-out` | `m33-sgx`・`x86`・`z80`・`68000`（4 形式）でも複数 ELF オブジェクト（`.o`、`.c`+`.o` 混在）を各実行形式へリンクできるようにし、`-T`（フラット形式のみ）・`-Map`・`--disasm-out`・`-d` に対応した。`sgcc_link.c` の ELF 読み込みをビッグエンディアン（68000）対応にし、共通 `elink_ctx_t` でセクション収集・配置（`sgcc_link_layout`／既定配置）・WEAK/GLOBAL/LOCAL 解決・重複/未定義/`main` なし検査・Map・逆アセンブリを行う。68000 は `e_flags` 下位 2 ビットで形式（flat/Human68k/CP/M-68K/OS-9）を区別し、OS-9 は A6 相対再配置 `0x80`、非フラットは `-T` を明示エラー。M33 は実行時・組み込み BSS を WEAK、x86 と 68000 は `main` のある `.o` に `.text.startup`（x86 は BSS クリアと main 呼び出しの再配置、68000 は `__start`）を追加。`src/filer/fdisasm.c` を sgcc に組み込み全 CPU の `.o` とリンク済み形式の `-d`／`--disasm-out` を実装（6502 経路維持）。未定義の `__sgcc_*`／`__sgcc_std_*` は soft runtime オブジェクトを自動生成してリンク。試験: `test_sgcc` **235 OK / 0 NG**、`test_sgcc_z80` **90 OK / 0 NG**、`test_sgcc_68000` **206 OK / 0 NG**、`test_sgcc_x86` **48 OK / 0 NG**、`test_sgcc_6502` **255 OK / 0 NG**、`test_sgcc_link` **56 OK / 0 NG**、`ninja -C build sgcc` 成功（`sgcc.sgx` **671,272 B**・再配置 **7,786**）。未確認: 実機 RP2350B での新リンク機能（`S:/bin/sgcc.sgx` は旧版のまま）。未対応: 静的アーカイブ入力・GNU ld のデータ出力命令/OVERLAY/PHDRS。詳細は `docs/notes/sgcc_c99.md`・`docs/notes/sgcc_link.md`。 |
| 2026-12-17 | 実機でのオブジェクトリンクと共通ベンチマーク | 実機 RP2350B のシェルから新 `sgcc.sgx`（像 671,272 B・再配置 7,786、ファイル 702,416 B）を実行し、`crossbench.c` / `crossbench_gfx.c` の全 11 種（テキスト版 7・グラフィック版 4）で `-c` → `.O` 単体リンク（`--disasm-out`）→ `-d` の 33 手順がすべて終了状態 0。生成物 44 ファイルを `A:/crossbench/` に残した（各 11 種の `.O`・実行ファイル・`.DIS`・`.ODIS`）。ホスト生成物と実行ファイル 11・`.O` 11 が 22/22 バイト一致、逆アセンブリ 22 もパス差を除き 22/22 一致。実機で全 11 本を実行し終了状態 0（テキスト 7 本は 1,962 B がホストとバイト一致、グラフィック 4 本は `RESULT PASS`・画面チェックサム `AE352705`/`1071CC87` 一致）。一時フォルダ `A:/cbwork/` は削除し、ファイラーは `A:/` ルート（n=65）。詳細は `docs/notes/sgcc_c99.md`・`docs/notes/comrun.md`。 |

## 5. リンカースクリプトとセクション配置（2026-12-15 追記）

- **CLI**: `-T <script>`、`-T<script>`、`--linker-script=<file>`、`--linker-script <file>`。付けないときの出力は従来どおり。
- **ソース**: `__attribute__((section("name")))`（および `__section__("name")`）を関数・グローバル変数の宣言/定義に付けられる。既定の入力セクションは関数とスタートアップ/ランタイムが `.text`、文字列リテラルが `.rodata`、初期値ありグローバルが `.data`、初期値なしグローバル・スタック・作業用 bss が `.bss`。
- **スクリプト（GNU ld 風サブセット）**: `ENTRY`、`MEMORY { name : ORIGIN = ..., LENGTH = ... }`、`SECTIONS` の出力セクション（`address`、`(NOLOAD)`、`AT(expr)`、`AT> region`、`> region`、`= fill`/`FILL()`、入力 `*(.text .text.*)`・`KEEP`・`/DISCARD/`）と代入（`=`/`+=`/`-=`、`.`、`PROVIDE`）。式は四則・ビット・シフト・比較、`ORIGIN()`/`LENGTH()`/`ALIGN()`/`ADDR()`/`LOADADDR()`/`SIZEOF()`/`DEFINED()`/`ABSOLUTE()`/`MAX()`/`MIN()`。未配置セクション・MEMORY 超過・VMA/LMA の重なり・後ろ向きの `.` をエラーにする。
- **ターゲット制約**: M33 SGX は連続像（VMA==LMA）で `.bss` を読み込み像の後ろに 4 バイト整列で置き、再配置表を写し直す。`ENTRY` は `_sgcc_start`/`__sgcc_start` 可、`ENTRY(main)` は起動コードを飛ばすので注意。Z80 CP/M-80 は 0x0100〜0x0122 の固定部の後ろ（>=0x0123）に置き 0xFE00 以下の連続 `.COM`。6502 CP/M-65 は固定ヘッダ/起動コードの後ろに置き、番地はロードベース相対で再配置表を新しい位置へ写してソート・重複除去し、ページ数と表位置を再計算。x86 DOS `.COM` は起動コードを 0x0100 に置き VMA==LMA、`.bss` は起動コードが最小〜最大範囲をクリアする。
- **共通エンジン**: `sgcc_link_layout()` はターゲット非依存の断片配列を受け取り、複数 MEMORY・VMA/LMA 分離・`AT>`・`NOLOAD`・`FILL` を扱う。既存 4 ターゲットは実行形式の制約を検査するが、将来の raw/ベアメタル用ターゲットも同じエンジンを使える。
- **確かめ**: `scripts/host_sgcc/test_link_unit.c` 26 OK、`scripts/test_sgcc_link.py` 43 OK / 0 NG、`scripts/test_sgcc_x86.py` 6 OK / 0 NG、既存試験維持。詳細は `docs/notes/sgcc_link.md`。


## 6. 68000 バックエンド（`--target=68000`、2026-12-15 追記）

- **ソース**: `apps/sgcc/target_68000.c`、`apps/sgcc/sgcc_target.c`（登録・別名）、
  `apps/sgcc/sgcc_parse.c`（グローバル初期化のビッグエンディアン書き込み）、
  `scripts/host_cpu/run_m68k.c`（ホストの模擬モニター）、
  `scripts/test_sgcc_68000.py`、`scripts/test_sgcc_link.py`（68000 結合試験）。
- **データモデル**: `char` 8（符号なし）・`short` 16・`int` 32・`long` 32・ポインタ
  32 ビット、整列 1/2/2/2、ビッグエンディアン。`--cpu` は `68000` 系の別名のみ。
- **実行形式**: 0x0000 の初期 SSP、0x0004 の初期 PC、0x00BC の `TRAP #15` ベクタ
  （画像内の `RTE` の `__trap15`）からなる固定ベクタ表＋0x0100 以降のフラットな
  コード/rodata/data。`.bss` はファイルに含めず起動コードが 0 で埋める。既定の初期
  SSP は `0x000FF000`。モニターの約束は `TRAP #15` の D0=0（終了・D1=状態）／
  D0=1（文字出力・D1=文字）。
- **リンカースクリプト**: `-T` 対応。ベクタ表は 0..0xFF 固定、断片は 0x0100 以上、
  読み込み断片は VMA==LMA・NOLOAD 不可、`.bss` は非重複で起動コードが範囲をクリア、
  `ENTRY` でベクタ 4、スクリプトの `__stack_top` でベクタ 0 を上書きできる。
- **試験結果**: 状態の表の 68000 の行と `docs/notes/sgcc_68000.md` を参照。
- **次の仕事（ユーザー指示 2026-12-15）**: 68000 のハーネス（comrun/ファーム）は
  **OS-9・CP/M（CP/M-68K）・Human68K** に対応する。sgcc の出力は独自のフラット
  イメージであり、これらの OS の実行ファイル形式のロードはハーネス側で別途行う。


## 7. 68000 の出力形式（2026-12-16 追記）

- `--target=68000`（フラット `.bin`）に加え、`--target=68000-human`（Human68k `.X`）、
  `--target=68000-cpm`（CP/M-68K `.68K`）、`--target=68000-os9`（OS-9/68K モジュール）を
  追加した。別名は `docs/notes/sgcc_68000.md` を参照。`-T` はフラット専用。
- ランタイムの文字出力・終了は、フラットは `TRAP #15`、Human68k は F-line、CP/M-68K は
  `TRAP #2`、OS-9 は `TRAP #0` に分ける。局所変数のフレームポインタは全形式で `A5`。
- OS-9 は位置独立コード（PC 相対の呼び出し/分岐 ±32KB（届かない先はデータ領域の飛び先の表を通す）、`d16(A6)` のデータ参照 64KB まで）、
  `M$IData` と 2 本の `M$IRef` 表、4AFC ヘッダのパリティと CRC を出す。
- 共通ベンチマーク `apps/crossbench/crossbench.c`（テキスト）と
  `apps/crossbench/crossbench_gfx.c`（グラフィック、sgnano 専用）を追加。sgcc の
  全 CPU 向けに組み込みヘッダ `<gfx.h>` と `gfx_*` を追加した（詳細は `docs/notes/comrun.md`）。

## 8. Z80・6502 の小さな libc（2026-12-18 追記）

- `malloc`・`calloc`・`realloc`・`free` と、内蔵の `<stdio.h>` が下回りに使う `__sgx_read_file`・
  `__sgx_write_file`・`remove`・`rename` を、main から辿って使われているときだけ C のソース
  （`apps/sgcc/sgcc_libc_rt.inc`）として足す（`sgcc_libc_prepare`）。それまでは 0 や誤りを返す仮の関数だった。
- 下回りは組み込みの `int __sgcc_bdos(int func, void *arg)`（Z80 は C=func・DE=arg・CALL 5、6502 は
  Y=func・A/X=arg・JSR __bdos、戻り値は A）。ファイルは FCB（ドライブ・8.3）で BDOS 15・16・19〜23・26。
  書くと 128 バイトのレコードの残りを 0x1A で埋め、読むときは最後のレコードの末尾の 0x1A を落とす。
- ヒープ: Z80 は像の終わり（`__bss_end`）から 0006h の BDOS の番地の 256 バイト手前まで、6502 は
  TPA の終わり（ヘッダの頁数）から BDOS の入口（ヘッダ +5）の 256 バイト手前まで。頭 4 バイトの塊を
  先頭から探し、空きは探すときにつなぐ。
- `printf`・`scanf` の内部から届く `malloc` は数えない（整形が 256 バイトを越えたときだけ使う。数えると
  浮動小数点の `printf` が 6502 で 64KB を越えた）。ヒープを使わないプログラムでは、256 バイトを越える
  1 回の `printf` は今までどおり失敗する。
- 自分で `malloc` などを定義したら、その組（ヒープ・ファイル）は足さない。main の無いオブジェクト（`-c`）にも
  足さない（【訂正 2026-12-19】`-c` では参照だけを残し、リンクのときに要る組を 1 回だけ足す）。x86 と 68000 は未対応（今までどおり仮の関数）。`printf`・`fprintf` は浮動小数点の部品まで
  入るので、ファイルと一緒に使うと Z80・6502 では 64KB を越えやすい。

**2026-12-19: x86 と 68000（4 形式）にも**

- `malloc` 系と `<stdio.h>` のファイルが、x86（DOS `.COM`）・68000 のフラット・Human68k・CP/M-68K・OS-9 でも使える。
  x86 も、ほかと同じ FILE つきの `<stdio.h>` になった（整数だけの `printf` は小さい実行時の版のまま）。
- 下回り `__sgcc_f_open` / `_read` / `_write` / `_close` / `_remove` / `_rename`: x86 は INT 21h、Human68k は DOS コール、
  OS-9 は I$ の呼び出し（名前の変更は写して消す）、フラットは `TRAP #15` の D0=0x6801〜0x6806（A0 = 引数の並び）。
  CP/M-68K は `__sgcc_bdos` と FCB。
- ヒープ: x86 は `.bss` の終わりから 0xF000、フラットと CP/M-68K は `.bss` の終わりからスタックの 64KB 手前まで、
  Human68k と OS-9 は OS から 512KB（取れなければ半分ずつ）。
- `fopen` の受け場は中身に合わせて伸びる（全ターゲット。`int` が 16 ビットのものは 32,765 バイトまで、越えれば
  `fopen` が失敗する）。以前は 4,095 バイトを越えるファイルの先頭だけを黙って読んでいた。

## 9. 最適化の段（`-O0` / `-O1` / `-Os`、2026-12-19 追記）

| 段 | すること |
|---|---|
| `-O0` | 愚直な生成（切り分け用）。使わない static 関数を出さないことだけはする |
| `-O1` | 式の木の畳み込み・使わない式の削除、番地と定数の直接の使用、局所のレジスタ / 固定番地への割り当て、のぞき穴 |
| `-Os`（**既定**） | `-O1` に、大きさを優先する選び方（共通の列を補助ルーチンへ、など）を足す |

- 対象は全ターゲット（M33・x86・6502 / 65C02・Z80・68000 の 4 形式）。生成の本体は `sgcc_opt.inc`（木）と
  `sgcc_plan.inc`・`sgcc_6502_opt.inc`・`sgcc_z80_opt.inc`、M33・x86・68000 は各 `target_*.c`。
- 段を変えても結果は同じであること。確かめは `scripts/sgcc_adv/diff_opt.py`（`-O0` と出力・終了状態を突き合わせる）。
- 組み込みヘッダの static 関数と、M33 以外の実行時（ソフト浮動小数点・printf）は、呼ばれているものだけを読む。

## 10. Cray-1 ターゲット（`--target=cray1` → `.cry`、2026-12-25 追記）

- 64-bit LP64 ビッグエンディアン Cray-1 向けバックエンド（`apps/sgcc/target_cray1.c`・`apps/sgcc/cray1/`）。既定出力は `a.cry`。
- 24 本の C99 標準ヘッダ・`crt0.asm`・`cray1_rt.asm`・libc ソースを `cray1_rt_bundle.inc` として内蔵し、単体で `.cry` を生成できる（`-S` アセンブリ出力・`-E` プリプロセス出力・`-I`・`-D`・複数 `.c` 入力に対応）。
- 未対応: `-c`（ELF オブジェクト）・`-T`・`-Map`・`--disasm-out`（明示エラー）。`--disasm`（`-d`）は `.cry` の逆アセンブルに対応。詳細は `docs/notes/cray1.md`。
