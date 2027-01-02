# sgcc マニュアル — sgnano 自前 C99 コンパイラ

対象: sgnano α4 開発（`alpha4`、`sgcc 0.8.0`、SGX ABI 5.47） / 更新日: 2027-01-02

本書は、sgnano の自前 C99 コンパイラ **sgcc**（外部ストレージの `bin/sgcc.sgx`、例 `A:/bin/sgcc.sgx`、MIT ライセンス）の使い方をまとめたマニュアルです。要点だけを見たいときは `man sgcc`、CPU ごとの実行環境は [comrun_guide.md](comrun_guide.md) と各 CPU ガイドも参照してください。

---

## 1. 概要

sgcc は、外部のアセンブラ・リンカ・C ライブラリを使わずに、1 つの C ソースファイルから実行ファイルを直接生成するコンパイラです。sgnano 実機の SGX プログラムとしても、ホスト PC 上のコマンドとしても動きます。

- **フロントエンド**（プリプロセッサ・字句解析・型システム・構文解析）はターゲットに依存しません。
- **バックエンド**は差し替え式で、現在は **m33-sgx**（ARM Cortex-M33 Thumb-2 / RP2350 DCP）、**x86**（8086/186/286 + 8087/287）、**6502/65C02**、**Z80**、**68000** の 5 系統があります。
- m33-sgx は C99 の c-testsuite 220 本すべて（220/220）をコンパイル・実行でき、C99 標準ヘッダ 24 本をすべて内蔵しています。
- レトロ CPU 向けは、実行環境（comrun）や OS の形式に合わせた `.COM` / 実行ファイルを直接出力します。

---

## 2. 起動とオプション

### 2.1 書式

```text
sgcc [オプション] <file.c> [file.o ...]
```

単一の C ファイルから実行ファイルを作るほか、`-c` で作った ELF オブジェクト（`.o`）や `.c` と `.o` を混ぜてリンクできます（複数入力は `-c` 以外）。オブジェクトを渡したときは ELF の機械・形式からターゲットを判定します（`.o` がある場合はオブジェクトの判定が優先されます）。

実機では `A:/bin` がシェルの PATH に入っているので、シェルやファイラーから `sgcc` と名前だけで実行できます（`A:/bin/sgcc.sgx`）。ファイルのパスは sgnano のパス（`A:/work/hello.c` など）で指定します。

実機（sgnano・sgcore）では、`sgcc.sgx` と `sgcc.ovl` の **2 つのファイルを同じフォルダに置いてください**。`sgcc.sgx` は常駐する部分で、コード生成・逆アセンブラ・内蔵ヘッダ・実行時のソースは `sgcc.ovl` に入っており、要る分だけを PSRAM に読み込みます。2 つは同じ版の組でなければならず、違っていると `does not match this sgcc.sgx` と知らせて終わります。Linux 版と Windows 版は 1 つのファイルです。

PSRAM の最大使用量の目安（`printf` を使う小さなプログラム。QEMU で測定）は、`m33-sgx` で約 0.7〜0.75 MB です。ほかのターゲットで浮動小数点の `printf` などを使うと、実行時のソースもコンパイルするので約 1.4〜2.2 MB になります。

```text
sgcc --target=x86 hello.c -o A:/hello.com
sgcc --target=6502 --cpu=65c02 hello.c -o A:/hello.com
sgcc hello.c -o A:/hello.sgx
```

### 2.2 オプション一覧

| オプション | 内容 |
|---|---|
| `-o <file>` | 出力ファイル名。省略時はターゲットの既定名（`a.sgx`、`a.com`、`a.bin`、`a.x`、`a.68k`、`a.os9`、`a.vax`、`a.out`） |
| `--target=<name>` / `-target <name>` | ターゲットを指定（既定 `m33-sgx`） |
| `-O0` / `-O1` / `-Os` | 最適化の段（既定 `-Os` = 大きさを小さく。`-O0` は愚直、`-O1` は軽微な最適化） |
| `--cpu=<name>` / `--cpu <name>` | ターゲットの CPU を指定（下の表） |
| `--fpu=<name>` / `--fpu <name>` | FPU 指定（x86: `none` 既定・`8087`・`287`、`on`/`yes`/`1`/`87` は CPU に合わせる。i386〜pentium3: `387`/`486`/`586`/`686` 既定［486SX は `none` 既定］・`487`・`none`） |
| `-T <script>` / `-T<script>` | GNU ld 風のリンカースクリプト（フラット形式専用。オブジェクトリンクでも使用可） |
| `--linker-script=<file>` / `--linker-script <file>` | 同上 |
| `-c` | 1 つのソースから ELF32 オブジェクト（`.o`）を出力（全ターゲット。`-o` 省略時は入力名 `.o`） |
| `-d` / `--disasm` / `--disassemble` | ELF オブジェクトまたはリンク済みの実行ファイルを逆アセンブルして端末へ出力 |
| `-Map <file>` / `--map=<file>` / `-Map<file>` | リンク時にセクション・シンボルのマップを出力 |
| `--disasm-out <file>` | リンク時にシンボル付きの全体逆アセンブリを出力 |
| `--list-targets` | ターゲット一覧を表示 |
| `-I<dir>` / `-I <dir>` | インクルード探索フォルダを追加（最大数まで） |
| `-D<NAME>[=<VAL>]` / `-D <NAME>` | プリプロセッサマクロを定義 |
| `-E` | プリプロセスの結果だけを端末へ出力 |
| `--version` | 版を表示 |
| `-h` / `--help` | 使い方を表示 |

終了状態は成功で 0、コンパイルエラーで 1 です。エラーは端末の標準エラー（`term_write_err`）に出ます。

### 2.3 ターゲットと CPU の一覧

| ターゲット | 別名 | 出力形式 | 既定拡張子 | `--cpu` |
|---|---|---|---|---|
| `m33-sgx` | `arm` | SGX 実行ファイル（`.sgx`、再配置表付き） | `.sgx` | （なし） |
| `x86` | （なし） | 16 ビット MS-DOS `.COM` | `.com` | `8086`（既定）、`186`、`286`、NEC の `v20`/`v30`、`v25`/`v35`、`v33`/`v53`（`<necv.h>`、2.4 節） |
| `i386` | `386`、`80386`、`x86-32`、`ia32`、`i386-elf`、`i386-linux` | 32 ビット Linux 静的 ELF32 / `--fmt=flat` / ELF32 `.o` | `.out` | `386`（80387 既定有効） |
| `i386-pe` | `pe`、`pe32`、`win32`、`i386-win32` | 32 ビット Windows PE32 `.EXE` / `.DLL` | `.exe` | `386`（80387 既定有効） |
| `i386-dos32` | `dos32`、`dos4gw`、`dos32a`、`i386-le`、`le` | DOS/4GW・DOS/32A Linear Executable（`LE` `.EXE`） | `.exe` | `386`（80387 既定有効） |
| `i486` / `i486-pe` / `i486-dos32` | `486`、`80486`、`486dx`、`486-pe`、`486-dos32` | Linux ELF32 / Win32 PE32 / DOS32 LE（`BSWAP`・`XADD`・`CMPXCHG`・16B 整列） | `.out` / `.exe` | `486`（既定、486 FPU 有効）、`486dx`、`486sx` |
| `i586` / `i586-pe` / `i586-dos32` | `586`、`pentium`、`p5`、`pentium-pe`、`pentium-dos32` | Linux ELF32 / Win32 PE32 / DOS32 LE（`RDTSC`・`CPUID`・`CMPXCHG8B`・LE `cpu=4`） | `.out` / `.exe` | `586` / `pentium`（既定、Pentium FPU 有効） |
| `pentium-mmx` / `pentium-mmx-pe` / `pentium-mmx-dos32` | `i586-mmx`、`mmx`、`p55c`、`mmx-pe`、`mmx-dos32` | Linux ELF32 / Win32 PE32 / DOS32 LE（`<mmintrin.h>` MMX SIMD 57 命令・`EMMS`） | `.out` / `.exe` | `pentium-mmx`（FPU＋MMX 有効） |
| `i686` / `i686-pe` / `i686-dos32` | `686`、`pentiumpro`、`pentium-pro`、`ppro`、`p6`、`686-pe`、`686-dos32` | Linux ELF32 / Win32 PE32 / DOS32 LE（`CMOVcc`・`FUCOMIP`・`RDPMC`・LE `cpu=5`） | `.out` / `.exe` | `686` / `pentiumpro`（P6 FPU 有効、MMX なし） |
| `pentium2` / `pentium2-pe` / `pentium2-dos32` | `pentium-ii`、`p2`、`pii`、`pentium2-pe`、`pentium2-dos32` | Linux ELF32 / Win32 PE32 / DOS32 LE（P6 `CMOVcc`/`FUCOMIP`＋`<mmintrin.h>` MMX） | `.out` / `.exe` | `pentium2`（P6 FPU＋MMX 有効） |
| `pentium3` / `pentium3-pe` / `pentium3-dos32` | `pentium-iii`、`p3`、`piii`、`sse`、`pentium3-pe`、`pentium3-dos32` | Linux ELF32 / Win32 PE32 / DOS32 LE（`<xmmintrin.h>` SSE1 128-bit float SIMD＋SSE-MMX・`SFENCE`・`PREFETCH`） | `.out` / `.exe` | `pentium3`（P6 FPU＋MMX＋SSE 有効） |
| `k6-2` / `k6-2-pe` / `k6-2-dos32` | `k62`、`amd-k6-2`、`3dnow`、`k62-pe`、`k62-dos32` | Linux ELF32 / Win32 PE32 / DOS32 LE（P5＋MMX＋`<mm3dnow.h>` 3DNow! 21 命令・`FEMMS`・`PREFETCH`/`PREFETCHW`・`SYSCALL`/`SYSRET`） | `.out` / `.exe` | `k6-2`（P5 準拠・CMOV なし） |
| `k6-2+` / `k6-2+-pe` / `k6-2+-dos32` | `k62+`、`k6-2plus`、`3dnow+`、`k62+-pe`、`k62+-dos32` | Linux ELF32 / Win32 PE32 / DOS32 LE（3DNow!＋3DNow!+ 拡張 5 命令 `PF2IW`/`PI2FW`/`PFNACC`/`PFPNACC`/`PSWAPD`） | `.out` / `.exe` | `k6-2+`（3DNow!+ 有効） |
| `k6-3` / `k6-3-pe` / `k6-3-dos32` | `k63`、`k6-iii`、`amd-k6-3`、`k63-pe`、`k63-dos32` | Linux ELF32 / Win32 PE32 / DOS32 LE（K6-III 3DNow!、`--cpu=k6-3+` で K6-III+ 3DNow!+ 有効） | `.out` / `.exe` | `k6-3` / `k6-3+` |
| `ct386` / `-pe` / `-dos32` | `super386`、`ct-386`、`ct38600`、`ct38605` | Linux ELF32 / Win32 PE32 / DOS32 LE（`<ct386.h>`） | `.out` / `.exe` | `ct386`（386 相当＋FPU） |
| `ibm386slc` / `-pe` / `-dos32` | `386slc` | 同上（`<ibmslc.h>` `RDMSR`/`WRMSR`） | `.out` / `.exe` | `ibm386slc`（386 相当＋FPU） |
| `ibm486slc2` / `-pe` / `-dos32` | `486slc2`、`486slc`、`bluelightning` | 同上（＋`INVD`/`WBINVD`） | `.out` / `.exe` | `ibm486slc2`（486 相当＋FPU）、`bluelightning` |
| `cyrix-mii` / `-pe` / `-dos32` | `6x86mx`、`mii`、`m2` | 同上（`<cyrixmmx.h>` EMMI 12 命令） | `.out` / `.exe` | `cyrix-mii`（P6＋MMX） |
| `via-c3` / `-pe` / `-dos32` | `nehemiah`、`c3` | 同上（`<viapadlock.h>` 乱数・AES） | `.out` / `.exe` | `via-c3`（P6＋MMX＋SSE） |
| `via-c7`、`via-nano` / `-pe` / `-dos32` | `c7`、`esther`、`nano`、`isaiah` | 同上（＋AES-CTR・SHA-1/256・`MONTMUL`） | `.out` / `.exe` | `via-c7`、`via-nano`（P6＋MMX＋SSE） |
| `kaixian` / `-pe` / `-dos32` | `zhaoxin`、`kx5000`、`kx6000`、`kx7000` | 同上（`<zhaoxingmi.h>` SM2/SM3/SM4 など） | `.out` / `.exe` | `kaixian`（P6＋MMX＋SSE、32 ビット） |
| `athlon` / `-pe` / `-dos32` | `k7`、`duron`、`thunderbird` | 同上（`<mm3dnow.h>` 3DNow!+ と MMX 拡張） | `.out` / `.exe` | `athlon`（P6＋MMX＋3DNow!+） |
| `athlon-xp` / `-pe` / `-dos32` | `athlon-4`、`athlon-mp`、`geode-nx` | 同上（＋`<xmmintrin.h>`） | `.out` / `.exe` | `athlon-xp`（＋SSE） |
| `pentium4` / `-pe` / `-dos32` | `p4`、`willamette`、`northwood`、`pentium-m` | 同上（＋`<emmintrin.h>`） | `.out` / `.exe` | `pentium4`（P6＋MMX＋SSE＋SSE2） |
| `prescott` / `-pe` / `-dos32` | `pentium4e`、`yonah`、`core-duo` | 同上（＋`<pmmintrin.h>`） | `.out` / `.exe` | `prescott`（＋SSE3） |
| x86-64 の各ターゲット | 2.5 の表 | Linux 静的 ELF64 / ELF64 `.o`。`-pe` は Windows PE32+ `.EXE` / `.DLL` | `.out` / `.exe` | 2.5 の表 |
| `6502` | `cpm65`、`cpm65-6502`、`6502-cpm65` | CP/M-65 再配置可能 `.COM` | `.com` | `6502`（既定）、`65c02` |
| `z80` | `cpm80`、`cpm-z80`、`cpm80-z80` | CP/M-80 `.COM` | `.com` | `z80`（既定） |
| `6809` | `mc6809`、`m6809`、`6809e`、`6309`、`6809-flat` | 素の像（`$0000` から） | `.689` | `6809` |
| `6809-os9` | `os9-6809`、`m6809-os9`、`mc6809-os9`、`6309-os9`、`coco-os9` | OS-9/6809 モジュール | `.os9` | `6809` |
| `vax` | `microvax`、`microvax2`、`uvax2`、`vax-11`、`vax-flat` | 素の像（`SGVAX` の頭、`0x1000` から） | `.vax` | `vax`（既定）、`microvax`、`cvax`、`vax780` |
| `vax-bsd` | `vax-43bsd`、`vax-4.3bsd`、`vax-aout`、`43bsd` | 4.3BSD の a.out（`0413`、`--fmt=omagic` で `0407`） | `.out` | `vax` と同じ |
| `68000` | `m68k`、`mc68000`、`68k`、`m68000` | 固定ベクタ表付きフラット画像 | `.bin` | `68000` |
| `68000-human` | `human68k`、`human68k-68000`、`68000-human68k`、`x68000`、`68000-x` | Human68k `.X` | `.x` | `68000` |
| `68000-cpm` | `cpm68k`、`cpm-68k`、`68000-cpm68k`、`68000-cpm-68k` | CP/M-68K `.68K` | `.68k` | `68000` |
| `68000-os9` | `os9`、`os9-68000`、`m68k-os9`、`68000-os9k` | OS-9/68K モジュール | `.os9` | `68000` |

`--fpu` は `x86` だけで有効です。`--cpu` の未知の値や未対応 CPU（`65816`、`z180`、`68010` など）はコンパイルエラーになります。

---

### 2.4 互換 CPU の独自命令

ヘッダは対応する CPU を選んだときだけ使えます。ほかの CPU で読み込むとエラーになります。

| ヘッダ | 関数 | 注意 |
|---|---|---|
| `<necv.h>` | `__nec_test1/set1/clr1/not1`、`rol4/ror4`、`add4s/sub4s/cmp4s`、`ins/ext` ほか | `brkem`（8080 モード）は V20/V30、`brkxa/retxa` は V33/V53、`stop/fint/retrbi/movspa` は V25/V35 だけ |
| `<ct386.h>` | `__ct_scall(番号)`、`__ct_sret/sresume/svector` | `SCALL` 以外は SuperState V モードの中だけで有効。`lcfg`、`scfg`、`rgpr` などはインライン asm で命令符号だけを出す（オペランドの規約は公開資料で確かめられていない） |
| `<ibmslc.h>` | `__ibm_rdmsr/wrmsr`、`__ibm_invd/wbinvd` | 特権命令。`invd/wbinvd` は 486SLC2 以降 |
| `<cyrixmmx.h>` | `_mm_ave_pu8`、`_mm_addsiw`、`_mm_machriw` ほか 12、`__cyrix_smint/rdshr/wrshr` | EMMI は CCR7 の設定で有効になる。`<xmmintrin.h>` とは同時に使えない（命令符号が重なる） |
| `<viapadlock.h>` | `__via_xstore`、`__via_xcrypt_ecb/cbc/cfb/ofb/ctr`、`__via_xsha1/xsha256`、`__via_montmul`、`__via_altinst` | 制御語・IV・鍵・ハッシュの状態は 16 バイト境界に置く。`ctr` 以降の 4 つは C7 以降、`altinst` は C3 だけ |
| `<zhaoxingmi.h>` | `__zx_sm3`、`__zx_sm4`、`__zx_sm2`、`__zx_xsha384/xsha512`、`__zx_montmul2`、`__zx_xmodexp` | `<viapadlock.h>` も含む。`sm2` は KX-6000G 以降で、レジスタを構造体で渡す |

ハッシュの状態は `VIA_PHE_STATE_BYTES`（128）バイト以上を取り、先に初期値を入れます。

```c
#include <viapadlock.h>
static unsigned char raw[VIA_PHE_STATE_BYTES + 15];

void sha256(unsigned char out[32], const void *msg, unsigned int len) {
    unsigned int *st = (unsigned int *)(((unsigned int)raw + 15u) & ~15u);
    VIA_SHA256_INIT(st);
    __via_xsha256(st, msg, len);
    for (int i = 0; i < 32; i++) out[i] = (unsigned char)(st[i / 4] >> (24 - 8 * (i % 4)));
}
```

実行ファイル（ELF・PE32・LE）には CPU の種別が残りません。Super386 と Cyrix の独自命令は通常の MMX・SSE と命令符号が
重なるので、逆アセンブルするときは `sgcc --disasm --target=ct386 app.exe` のように CPU を指定します。`.o` は指定不要です。

### 2.5 x86-64

64 ビットのコードを出すターゲットです。名前に `-pe` を付けると Windows の PE32+ になります。

| ターゲット | 別名 | 使える命令 |
|---|---|---|
| `x86-64` | `amd64`、`x86_64` | SSE2 まで |
| `athlon64` | `k8`、`opteron`、`sempron64`、`turion64` | SSE2、3DNow!+。`--cpu=athlon64-sse3` で SSE3 |
| `k10` | `amdfam10`、`phenom`、`barcelona`、`athlon2` | SSE3、SSE4a、POPCNT、LZCNT、3DNow!+ |
| `bobcat` | `btver1` | SSSE3、SSE4a、POPCNT、LZCNT |
| `bdver1` | `bulldozer`、`amd-fx` | SSE4.2、SSE4a、AES、PCLMULQDQ、POPCNT、LZCNT（AVX・FMA4・XOP は未対応） |
| `nocona` | `prescott64`、`pentium-d`、`em64t` | SSE3 |
| `core2` | `core2duo`、`merom`、`conroe` | SSSE3 |
| `penryn` | `wolfdale`、`yorkfield` | SSE4.1 |
| `nehalem` | `corei7`、`bloomfield`、`lynnfield` | SSE4.2、POPCNT |
| `westmere` | `clarkdale` | SSE4.2、POPCNT、AES、PCLMULQDQ |
| `x86-64-v2` | `x86_64-v2` | SSE4.2、POPCNT |

SIMD のヘッダは、その命令を持つターゲットだけで読み込めます。`<emmintrin.h>`（SSE2）、`<pmmintrin.h>`（SSE3）、
`<tmmintrin.h>`（SSSE3）、`<smmintrin.h>`（SSE4.1）、`<nmmintrin.h>`（SSE4.2）、`<wmmintrin.h>`（AES・PCLMULQDQ）、
`<ammintrin.h>`（SSE4a）、`<popcntintrin.h>`、`<lzcntintrin.h>` があり、`<x86intrin.h>` はそのターゲットで使える分をまとめて読み込みます。

- 呼び出し規約は Linux が System V、Windows が Microsoft x64 です。`long` は Linux が 64 ビット、Windows が 32 ビットです。
- `.o` は gcc の `.o` と混ぜて sgcc でリンクできます。sgcc の `.o` は標準関数を内部の名前で呼ぶので、`gcc` や `ld` だけではリンクできません。gcc 側には `-fno-stack-protector -U_FORTIFY_SOURCE` を付けます。
- `__m128` などは構造体として実装しているので、これらを引数や戻り値にする関数は gcc の `.o` と受け渡しできません。
- リンカースクリプト（`-T`）と `--fmt=flat` は使えません。
- K8 以降の CPU を 32 ビットで使うときは、`athlon-xp`、`pentium4`、`prescott` を選びます。

## 3. データモデル

| ターゲット | `char` | `short` | `int` | `long` | `long long` | ポインタ | エンディアン | 整列（代表） |
|---|---|---|---|---|---|---|---|---|
| `m33-sgx` | 8（符号なし） | 16 | 32 | 32 | 64 | 32 | リトル | `double`・`long long` 8、その他 4 |
| `x86` | 8（符号なし） | 16 | 16 | 32 | 64（ソフト実行時） | 16 | リトル | 2 |
| `i386` 各形式 | 8（符号あり） | 16 | 32 | 32 | 64（ソフト実行時） | 32 | リトル | 4（80387 FPU 既定有効） |
| x86-64 | 8（符号あり） | 16 | 32 | 64（`-pe` は 32） | 64 | 64 | リトル | 8（SIMD の型は 16） |
| `6502` / `z80` | 8（符号なし） | 16 | 16 | 32 | 64（ソフト実行時） | 16 | リトル | 2 |
| `6809` 両形式 | 8（符号あり） | 16 | 16 | 32 | 64（ソフト実行時） | 16 | ビッグ | 1 |
| `vax` 両形式 | 8（符号あり） | 16 | 32 | 32 | 64（ソフト実行時） | 32 | リトル | 4（`short` は 2） |
| `68000` 各形式 | 8（符号なし） | 16 | 32 | 32 | 64（ソフト実行時） | 32 | ビッグ | 2（`char` は 1） |

- M33 の `float` は FPv5-SP の単精度（32 ビット）、`double` は IEEE 754 binary64（8 バイト、RP2350 DCP の `double_funcs` 表を使う）。
- M33 以外（x86・6502・Z80・68000）の `float`/`double`/`long long`/`_Complex` はソフトウェア実行時（`__sgcc_*`）で扱います。6502/Z80/x86 は実行時を含めたコードが各上限（64KB の `.COM` など）に収まる必要があります。
- x86 で `--fpu=8087`/`287` を指定すると、`float`/`double` の四則・比較・変換を x87 命令で生成します。`--fpu=none` でもソフト実行時で扱えます。

---

## 4. 言語仕様と対応機能

### 4.1 プリプロセッサ

- `#include`（`"..."` と `<...>`、組み込みヘッダ、`-I` の探索）、`#define`（オブジェクト形式・関数形式）、`#undef`
- マクロの可変引数（`...`、`__VA_ARGS__`）、文字列化 `#`、トークン連結 `##`、マクロ再スキャン
- `#if` / `#ifdef` / `#ifndef` / `#elif` / `#else` / `#endif`、`defined()`、定数式
- `#line`、`__LINE__`、`__FILE__`、`__DATE__`、`__TIME__`、行継続
- ターゲット固有の定義済みマクロ（各節参照）と、`-D` による追加定義
- C99 UTF-8 Unicode 識別子（日本語の変数・関数・構造体名など。全角空白など識別子に使えない文字は除外）

### 4.2 C99 言語機能

M33 を含む全ターゲットのフロントエンドは、次の C99 機能に対応します。

- 型: 基本型、`struct`、`union`、`enum`、`typedef`、配列、関数、ポインタ、`const`/`volatile`/`restrict`、`_Bool`、可変長配列（VLA）、フレキシブル配列メンバ
- 文: `if`/`else`、`for`（宣言つき `for (int i = ...)`）、`while`、`do`、`switch`/`case`/`default`、`break`/`continue`、`goto` とラベル、ブロック内宣言（混合宣言と文）
- 式: 全算術・ビット・比較・論理・条件（`?:`）、代入・複合代入、`++`/`--`、キャスト、`sizeof`、関数呼び出し、関数ポインタ、配列・構造体の初期化子、指定初期化子（`.x = 1`、`[2] = 3`、範囲 `[lo ... hi]`）、複合リテラル `(T){...}`
- 拡張: `__attribute__((...))`（`section("...")` と `packed` など）、GCC の文式 `({ ... })`、`_Generic`、可変長引数関数と `va_list`/`va_start`/`va_arg`
- 文字列リテラル・文字エスケープ（`\n`、`\xHH`、8 進など）、ワイド文字列と `wchar.h` の UTF-8 変換（M33）
- 最適化は行わず、読みやすい素直なコードを出します。

### 4.3 組み込み標準ヘッダ（24 本）と `<gfx.h>`・`<iconv.h>`

C99 標準ヘッダは 24 本すべてを組み込んでいます。

`<assert.h>` `<complex.h>` `<ctype.h>` `<errno.h>` `<fenv.h>` `<float.h>` `<inttypes.h>` `<iso646.h>` `<limits.h>` `<locale.h>` `<math.h>` `<setjmp.h>` `<signal.h>` `<stdarg.h>` `<stdbool.h>` `<stddef.h>` `<stdint.h>` `<stdio.h>` `<stdlib.h>` `<string.h>` `<tgmath.h>` `<time.h>` `<wchar.h>` `<wctype.h>`

このほか、次の 2 本を組み込んでいます。

- **`<gfx.h>`**: グラフィックブリッジ用（comrun の x86/6502/Z80/68000 フラット向けと、m33-sgx の SGX API 直実行。詳細は 8 章）。
- **`<iconv.h>`**: POSIX iconv（FreeBSD libc iconv / Citrus Project 由来、BSD-2-Clause / BSD-3-Clause、`sdk/sgx/ICONV_LICENSES.txt`）。m33-sgx は実装と変換表をヘッダに埋め込み、`iconv_open`・`iconv`・`iconv_close` をそのまま使えます。ほかのターゲット（x86・6502・z80・68000）は宣言だけで、呼ぶとリンク時に未定義参照になります。対応する文字コードは UTF-8・ASCII・Shift_JIS・ISO-2022-JP・EUC-JP・UTF-16LE・UTF-16BE で、sgcc の `<errno.h>` に `E2BIG`・`EBADF` を足しています。

ヘッダはソースに埋め込まれており、実機のフォルダにヘッダファイルを置く必要はありません。

---

## 5. ターゲット別の詳細

### 5.1 `m33-sgx`（ARM Cortex-M33 / SGX）

- 出力は `sgx_header_t`（84 バイト、magic `SGX1`、ABI 5.43 を要求）＋スタートアップ＋組み込みランタイム＋`.text`/`.rodata`/`.data`＋再配置表（絶対 32 ビット番地のオフセット表）です。`.bss` はファイルに含めず、ヘッダの `bss_size` で示します。
- スタートアップ `_sgcc_start` が入口引数の `api` を `__sgx_api` に保存し、`main(argc, argv)` を呼び出します。利用者は `int main(int argc, char **argv)` または `int main(void)` を書きます。
- 標準ライブラリ:
  - `printf`/`fprintf`/`sprintf`/`snprintf`/`puts`/`putchar`/`putint`、`fopen`/`fread`/`fwrite`/`fgetc`/`getc`/`fgets`/`fputc`/`fputs`/`fclose`/`fseek`/`ftell`/`remove`/`rename`、`stdin`/`stdout`/`stderr`
  - `stdin` は端末・パイプ・リダイレクトから読みます（sgnano・Linux・Windows・DOS・Human68k・OS-9・CP/M・HITAC 10 など）。Linux と sgnano のほかは、CR・CR LF も 1 つの改行（`\n`）として渡します。CP/M は Ctrl-Z、HITAC 10 は Ctrl-D が EOF です。`--target=68000`（フラットな像）・`--fmt=flat`・`x86-ne` には端末を読む口が無く、いつも EOF です
  - `stderr` は、標準エラーの口がある所ではそちらへ出ます。CP/M・HITAC 10・68000 のフラットな像・`x86-ne` では `stdout` と同じ所へ出ます
  - `malloc`/`calloc`/`realloc`/`free`（PSRAM のアロケータ）、`qsort`/`bsearch`、`strtol`/`atoi`/`rand`、文字列・メモリ関数
  - `<math.h>` の 33 関数（`sin`/`cos`/`sqrt`/`pow`/`exp`/`log`/`atan2` ほか）は RP2350 DCP の倍精度表へ、`float` 版はマクロまたは FPv5-SP 命令
  - `<fenv.h>` は実 FPSCR（`VMRS`/`VMSR`）へ、`<setjmp.h>` は `setjmp`/`longjmp`、`<time.h>`・`<locale.h>`・`<wchar.h>` など
- `printf` の `%lld` を含む 64 ビット整数、`%s`、`%c`、`%x` などに対応します。ファームの `vsnprintf` の都合で `%.17g` のような小数表示は有効数字が約 10 桁に制限されます（値そのものは binary64 で正しい）。
- `-T` の制約を含む詳細は 7 章を参照してください。

### 5.2 `x86`（MS-DOS `.COM`）

- 16 ビットのスモールモデル（CS=DS=ES=SS、near 16 ビットポインタ、`int` 16 ビット、`long` 32 ビット）の `.COM` を出力します。先頭が 0x100 です。
- `--cpu` は `8086`（既定）・`186`・`286`。`--fpu` は `none`（既定）・`8087`・`287`。`--fpu` を指定すると x87 の `float`/`double` 四則・比較・変換を生成します。
- 引数は右から左へスタックへ積み、呼ぶ側が片づけます。戻り値は 16 ビットが `AX`、32 ビットが `DX:AX`、浮動小数点が x87 の `ST0`。`BP`/`SP` 以外のレジスタは呼び出しで壊れてよい約束です。
- 組み込みランタイム: `putchar`・`puts`・`putint`・`printf`（`%c %s %d %u %x %X %o`、`l` 修飾）・`exit`/`abort`・`strlen`/`strcmp`/`strcpy`/`strncpy`/`memcpy`/`memmove`/`memset`/`memcmp`。32 ビットの乗除算・シフトはランタイム補助。`float`/`double`/`long long`/`_Complex` を使うと、ソフトウェア実行時（`__sgcc_*`、`printf` の浮動小数点など）がリンク時に加わります。
- **制限**: `malloc`/`calloc`/`realloc` の実体（0 を返すスタブ）、`fopen` などファイル I/O、`argc`/`argv` の実値、DOS `.EXE`/NE/PE、386 以降の命令。入出力は comrun の `INT 21h` 経由です。ソフト実行時を含むプログラムは `.COM` の上限（60KB 弱）に収める必要があります（x86 の詳細は [comrun_x86_guide.md](comrun_x86_guide.md)）。

### 5.3 `6502` / `65C02`（CP/M-65 再配置可能 `.COM`）

- `char` 8（符号なし）・`int` 16・`long` 32・ポインタ 16 ビット、リトルエンディアン。
- 出力は CP/M-65 の再配置可能 `.COM`: 7 バイトの頭（ZP 使用 32 バイト、TPA ページ数、再配置表の位置、`4C 00 00`）＋コード・データ＋ソフトウェアスタック 1024 バイト＋ 2 本の 4 ビット再配置表（ZP 参照用と絶対番地上位バイト用）。起動コードが pblock（165 バイト）の後ろまで TPA ページ数に含めます。
- `--cpu=65c02` ではゼロページの 0 クリアに `STZ` を使うなど 65C02 命令を出します。`--cpu=6502` は NMOS 命令だけです。65816 はエラーになります。
- 引数は右から左へソフトウェアスタックへ積み、呼ぶ側が片づけます。戻り値はゼロページの RES 経由。
- 組み込みランタイム: `putchar`・`puts`（CR LF）・`putint`（符号付き 10 進）・`exit`/`abort`・`strlen`/`strcmp`/`strcpy`/`strncpy`/`memcpy`/`memmove`/`memset`/`memcmp`。`float`/`double`/`long long`/`_Complex` と `printf` はソフトウェア実行時（`__sgcc_*`）をリンク時に加えて扱います。
- **制限**: `argc`/`argv` の読み取り、`malloc` の実体、ファイル I/O、65816。コード生成とソフト実行時は大きくなりやすく、実行時を含めて最大 0xFD00 バイト・253 ページに収める必要があります（詳細は [comrun_6502_guide.md](comrun_6502_guide.md)）。

### 5.4 `z80`（CP/M-80 `.COM`）

- `char` 8（符号なし）・`int` 16・`long` 32・ポインタ 16 ビット、リトルエンディアン。
- 出力は 0x0100 の `JP __start`、0x0103〜0x0122 の 32 バイト作業場、0x0123 以降のコード・データ、ソフトウェアスタック 1024 バイトとハードウェアスタック 1024 バイト。ヘッダや再配置表はありません。終端は 0xFE00 以下（最大 0xFD00 バイト）。
- 式の結果はゼロページ RES、左辺は OP、局所変数と引数はソフトウェアスタック、途中の値はハードウェアスタック。条件分岐は `JP cc,nn` で出します。比較は `__z80_cmp`、乗除算・シフトはランタイム補助。
- 組み込みランタイムと制限は 6502 と同様（`putchar`・`puts`・`putint`・`exit`/`abort`・文字列/メモリ関数）。`float`/`double`/`long long`/`_Complex` と `printf` はソフトウェア実行時をリンク時に加えて扱います。`argc`/`argv`、`malloc` の実体、ファイル I/O、Z180 は未対応です。実行時を含めて 0xFD00 バイト以内に収める必要があります（詳細は [comrun_z80_guide.md](comrun_z80_guide.md)）。

### 5.5 `68000` の 4 形式

データモデルは `char` 8（符号なし）・`short` 16・`int`/`long`/ポインタ 32 ビット、ビッグエンディアン、整列 1/2/2 です。フレームポインタは `A5`、引数は右から左へ 4 バイトずつ積んで呼ぶ側が片づけ、戻り値は `D0` です。

| 形式 | 出力の特徴 | 起動・標準入出力・終了 |
|---|---|---|
| `68000` | 固定ベクタ表（0x0000: 初期 SSP 0x000FF000、0x0004: 初期 PC、0x00BC: TRAP #15）＋ 0x0100 以降のコード・データ。`.bss` は起動コードが 0 埋め。`-T` 対応 | `TRAP #15`: D0=0 終了（D1 状態）、D0=1 文字出力、D0=0x6700+op でグラフィックブリッジ |
| `68000-human` | `0x4855` ヘッダ、テキスト、BSS、16 ビット差分語の再配置表 | F-line `$FFxx`（`_PUTCHAR` `$FF02`、`_EXIT2` `$FF4C` ほか） |
| `68000-cpm` | `0x601A` ヘッダ（テキスト・データ・BSS・シンボル・開始番地 0・再配置フラグ）、再配置語の組 | `TRAP #2` BDOS（2 文字出力・0 システムリセットなど）、`TRAP #3` BIOS |
| `68000-os9` | `0x4AFC` モジュールヘッダ（パリティ・CRC・`M$Exec`・`M$IData`・`M$IRef`）、位置独立コード（PC 相対 `d16`、データは `d16(A6)`） | `TRAP #0` の `I$Write`（0x8A）と `F$Exit`（0x06）ほか |

- 組み込みランタイム: `putchar`・`puts`（CR LF）・`putint`（符号付き 32 ビット）・`exit`/`_exit`/`abort`・`strlen`/`strcmp`/`strcpy`/`strncpy`/`memcpy`/`memmove`/`memset`/`memcmp`。`malloc` などは 0 を返すスタブです。`float`/`double`/`long long`/`_Complex` と `printf` はソフトウェア実行時（`__sgcc_*`）をリンク時に加えて扱います。
- **制限**: `argc`/`argv`（0/NULL）、`malloc` の実体・ファイル I/O、68010 以降の命令・FPU・MMU。`-T` はフラット画像（`68000`）専用で、非フラットではエラーです。
- **グラフィックブリッジ**（`<gfx.h>`）はフラット画像（`68000`）だけで使えます。非フラットではコンパイルエラーになります。
- OS-9/68K の位置独立コードでは、データの合計を 64KB 以内に収める必要があります。コードの大きさに決まりはありません。PC 相対の 16 ビットで届かない先（±32KB の外）へは、初期化データの終わりに置く飛び先の表（1 本 6 バイトの `JMP` 絶対番地。`M$IRef` で直す）を通して飛ぶので、そのぶんデータ領域を使います（詳細は [comrun_68000_guide.md](comrun_68000_guide.md)）。

### 5.6 `6809` の 2 形式

`char` 8（符号あり）・`int`/ポインタ 16・`long` 32 ビット、ビッグエンディアン、整列はすべて 1 です。MC6809 の命令だけを使います（`6309` は別名で、HD6309 の追加命令は出しません）。

**呼び出し規約**: 引数は右から左へ S に積み（`char` は 1 バイト、`int` は 2 バイト）、呼ぶ側が片づけます。戻り値は 1 バイトなら B、2 バイトなら D、4 バイトなら X:D（X が上位）、それより大きいものは呼ぶ側が渡した場所です。U・Y・S・DP は呼ばれた側が守り、D・X・CC は壊してかまいません。

| | `6809`（素の像） | `6809-os9`（モジュール） |
|---|---|---|
| ファイル | `$0000` の `LBRA` ＋ `$0003` の `SG6809` ＋ `$0009` の版 1、`$0010` からコード・データ。`.bss` は起動コードが 0 で埋める | `$87CD` の 13 バイトの頭（型/言語 `$11`、属性/版 `$81`、パリティ）＋名前＋コード＋データの初期値＋ CRC-24 |
| データ | 絶対番地 | Y がデータの先頭を指す。コードは位置独立・再入可能 |
| スタック | `$DF00` から下へ。像と変数がそこまで 256 バイト以内に迫ると誤り | 2048 バイト（`-T` の `__stack_size` で変更） |
| 入出力 | `$E000` からの 8 バイト（下の表） | `I$ReadLn` / `I$Write` / `I$WritLn`。改行は CR に直す |
| 終了 | `$E003` へ終了コードを書き、A に同じ値を入れて `SWI` | `F$Exit`（B が終了コード） |
| `argc`/`argv` | `argc` は 1、`argv[0]` は空文字列 | 引数の行を空白で区切って渡す |
| `malloc` | 変数の後ろからスタックの 2KB 手前まで | `F$Mem` で広げた領域（32KB から、取れるまで半分にする） |
| ファイル I/O | なし（読む `fopen` は失敗し、書いたときは `fclose` が `EOF` を返す） | `fopen`・`fread`・`fwrite`・`fseek`・`remove` など |

素の像の入出力（番地は `-T` の `__io_base` で変更）:

| 番地 | 読む | 書く |
|---|---|---|
| `+0` | bit0 受信あり、bit1 送信できる、bit2 入力の終わり | — |
| `+1` | 受信した 1 文字 | 標準出力 |
| `+2` | （使わない） | 標準エラー出力 |
| `+3` | （使わない） | 終了コード。機械が止まる |
| `+4`〜`+7` | 経過ミリ秒（上位が先） | — |

- `printf`（浮動小数点を含む）を使うと、`-Os` で約 18KB になります。整数の変換だけなら約 1KB です。
- **アセンブラ**: 関数の中の `asm("...")` に、改行で区切って Motorola の書式で書けます（`LDA #$12`、`LDD 2,S`、`LEAX name,PCR`、`FCB`/`FDB`/`FCC`、`OS9 #$06` など。`1:` や `.L:` はその関数の中だけのラベル）。`asm` を含む関数は、素の像では Y と U、OS-9 では U を入口で積むので、局所変数がなければ最初の引数は `6,S`（OS-9 は `4,S`）です。OS-9 では大域変数の名前をそのまま書くと、Y からの相対になります。
- `-S` は最適化後のアセンブリを出します。`-d` は `.689`・`.os9`・`.o` を逆アセンブルします。
- **制限**: `-T` の `SECTIONS` は素の像だけです（OS-9 は `__stack_size` などの代入だけ）。OS-9 のデータは 64KB 未満で、実際には機械の空きで決まります。実物の OS-9/6809 と実機での動作は確かめていません（エミュレータだけ）。

### 5.7 `vax` の 2 形式

`char` 8（符号あり）・`int`/`long`/ポインタ 32 ビット、リトルエンディアン、整列は 4（`short` は 2）です。MicroVAX（78032）が命令として持つものだけを使うので、VAX-11/780 から CVAX までで同じ像が動きます。文字列命令（`CMPC3`・`LOCC` など）・10 進・`EDITPC`・H_floating は出しません。`--cpu` は `vax`（既定）・`microvax`・`cvax`・`vax780` を受け付けますが、出るコードは同じです。

**呼び出し規約**: 引数は右から左へ積み（整数は 4 バイト、`double` は 8 バイト）、`CALLS` で呼びます。関数の先頭は 2 バイトの入口マスクです。戻り値は R0（`double` は R0/R1）、構造体・`long long`・複素数は呼ぶ側が渡した場所です。R2〜R11 は呼ばれた側が守ります。

| | `vax`（素の像） | `vax-bsd`（4.3BSD の a.out） |
|---|---|---|
| ファイル | `SGVAX` で始まる 32 バイトの頭（版 1、ロード番地 `0x1000`、入口、像と bss の大きさ、スタック）＋像 | 既定は `0413`（text と data は 1024 バイト単位、text はファイルの 1024 から）。`--fmt=omagic` で `0407`（頭の直後に text と data、全体を書き込める） |
| 番地 | `0x1000` から | 0 から |
| スタック | メモリの上の端から下へ 64KB（`-T` の `__stack_size` で頭に書く値を変更） | 4.3BSD が用意する |
| 既定の名前 | `a.vax` | `a.out` |

どちらも、入出力と終了は 4.3BSD のシステムコール（`CHMK`）で行います。素の像は、同じ番号の `CHMK` を受ける実行器かカーネルの上で動かします。使う番号は 1 `exit`・3 `read`・4 `write`・5 `open`・6 `close`・8 `creat`・10 `unlink`・17 `brk`・19 `lseek`・116 `gettimeofday`・128 `rename` です。`argc`/`argv`、`malloc`（`brk` で要るだけ伸ばす）、ファイル I/O が使えます。

**浮動小数点**: `float` は F_floating、`double` は D_floating（仮数 56 ビット）で、四則・比較・変換は命令で行います。IEEE 754 とは次の点が違います。

- 範囲は約 2.9e-39〜1.7e38 です（`<float.h>` の値もこれに合わせてあります）。`double` の桁は IEEE より多く、範囲は狭くなります。範囲を越える定数は端の値になります。
- 無限大・NaN・-0 はありません。`INFINITY` は最大の値、`NAN` は定義しません。`isnan`・`isinf` は常に 0 です。
- あふれと 0 での除算は例外（4.3BSD では `SIGFPE`）になります。下あふれは 0 です。
- ちょうど中間の値は、偶数側ではなく 0 から遠い側へ丸めます。

- **アセンブラ**: 関数の中の `asm("...")` に、4.3BSD の `as` の書式で書けます（`movl 4(ap),r0`、`addl3 $5,r0,r1`、`movb (r2)+,-(r3)`、`movl *name,r0`、`1:` と `1b`/`1f`、`.byte`/`.word`/`.long`/`.ascii`/`.space`/`.align`）。`asm` を含む関数は R2〜R11 をすべて守るので、自由に使えます。最初の引数は `4(ap)` です。
- `-S` は最適化後のアセンブリを、`-d` は `.vax`・a.out・`.o` の逆アセンブルを出します。関数の入口マスクは `.word` と表示します。
- **制限**: `-T` は記号への代入と `ENTRY` だけで、`SECTIONS` は使えません。a.out に記号表は付けません。4.3BSD の `libc.a` とのリンクはできません（sgcc のオブジェクトは ELF です）。動作はエミュレータ（`tests/hwtest/vaxrun`、sgnano_vax の CPU コア）で確かめ、a.out は MicroVAX II の模擬機で動く 4.3BSD の上でも `0413`・`0407` を確かめました。実物の VAX では確かめていません。

---

## 6. 組み込みランタイムと標準ヘッダの対応（要約）

| 機能 | m33-sgx | x86 | 6502 | Z80 | 68000 |
|---|---|---|---|---|---|
| 24 本の標準ヘッダ | すべて | すべて | すべて | すべて | すべて |
| `<gfx.h>` グラフィックブリッジ | ○（SGX API 直） | ○（comrun） | ○（comrun） | ○（comrun） | フラットのみ ○（comrun） |
| `<iconv.h>` 文字コード変換 | ○（実装込み） | 宣言のみ | 宣言のみ | 宣言のみ | 宣言のみ |
| `printf` / `sprintf` / `snprintf` | ○ | ○（ソフト実行時、サイズ制限あり） | ○（ソフト実行時、サイズ制限あり） | ○（ソフト実行時、サイズ制限あり） | ○（ソフト実行時） |
| 可変長引数関数 | ○ | ○ | ○ | ○ | ○ |
| `malloc`/`free` | ○ | スタブ（0） | スタブ（0） | スタブ（0） | スタブ（0） |
| ファイル I/O | ○（SGX API） | × | × | × | × |
| `putint` | ○（32 ビット） | ○（16 ビット） | ○（16 ビット） | ○（16 ビット） | ○（32 ビット） |
| `float`/`double` | ○（FPv5-SP / DCP） | ○（x87 またはソフト実行時） | ○（ソフト実行時、サイズ制限あり） | ○（ソフト実行時、サイズ制限あり） | ○（ソフト実行時） |
| `long long` | ○（64 ビット） | ○（ソフト実行時） | ○（ソフト実行時、サイズ制限あり） | ○（ソフト実行時、サイズ制限あり） | ○（ソフト実行時） |
| 構造体の値渡し・戻り値 | ○ | ○ | ○ | ○ | ○ |

---

## 7. オブジェクトリンク・リンカースクリプト（`-T`）とセクション配置

**オブジェクトリンク**: `-c` は ELF32 ET_REL（`.o`。x86-64 は ELF64）を出力します（`-o` 省略時は入力の `.c` を `.o` にした名前）。リンクには複数の `.o`、または `.c` と `.o` を混ぜて渡せます（`-c` 以外）。各ターゲットの実行ファイル形式（`.sgx`、`.COM`、`.bin`、`.x`、`.68k`、`.os9`）へリンクし、`-Map` でマップ、`--disasm-out` で全体逆アセンブリを出力します。`-d` は個別の `.o` とリンク済みの実行ファイルの逆アセンブリに対応します。`.o` の機械・形式（68000 は `e_flags` の形式ビット、x86 は CPU/FPU）からターゲットを判定し、異なる機械・形式のオブジェクトを混ぜるとエラーです。strong シンボルの重複・未定義参照（`main` なしを含む）もエラーです。実行時や組み込み BSS のシンボルは、複数オブジェクトで 1 実体にまとまるよう M33 は WEAK、x86/6502/Z80/68000 はオブジェクトごとの定義をリンク時にまとめます。`errno` とシグナルの表は、どのターゲットでもプログラム全体で 1 つです。

`x86-exe`（DOS MZ `.EXE`）も、small〜huge の全 5 モデルで `-c` とリンクに対応します。`.o` はメモリモデルを `e_flags` に持つので、リンクのときに `--model` を付け直す必要はありません。モデルの違う `.o` を混ぜるとエラーです。コードとデータのセグメントへの割り付けはリンカが節ごとに行い、`medium` の関数ポインタの中継もリンカが作ります。`-T`・`-Map`・`--disasm-out` は使えません（`.exe` の逆アセンブリは `--disasm`）。`-c` が無いのは `x86-ne`・`*-pe`・`*-dos32`・`cray1`・`agc`・`agc-64k`・`s370` です。このうち `x86-ne`・`*-pe`・`*-dos32`・`cray1` は `.c` を複数渡せます（1 つの単位にまとめて翻訳します。別のファイルの同じ名前の `static` は別物として扱います）。

`-T` で GNU ld 風サブセットのリンカースクリプトを渡せます。対象は **M33（`.sgx`）・Z80・6502・x86・6809 の素の像・68000 フラット画像**（単一 C ファイルでもオブジェクトリンクでも）で、非フラットの 68000（`.x`/`.68k`/`.os9`）では使えません。ソース側では `__attribute__((section("name")))`（`__section__("name")` も可）を関数・グローバルに付けられます。

- 既定の入力セクション: 関数とスタートアップ/ランタイムは `.text`、文字列リテラルは `.rodata`、初期値ありグローバルは `.data`、初期値なしグローバル・スタック・作業用 BSS は `.bss`。
- スクリプトで扱えるもの: `ENTRY(symbol)`、`MEMORY { name : ORIGIN = expr, LENGTH = expr }`、`SECTIONS` の出力セクション、`> region`、`AT(expr)` / `AT> region`、`(NOLOAD)`、`= fill`/`FILL()`、入力セクションのワイルドカード、`KEEP(...)`、`/DISCARD/`、代入（`=`/`+=`/`-=`、`.`、`PROVIDE`）。記号への代入は `SECTIONS` の外にも書けます。
- 式: 四則・ビット・シフト・比較・論理、`ORIGIN()`/`LENGTH()`/`ALIGN()`/`ADDR()`/`LOADADDR()`/`SIZEOF()`/`DEFINED()`/`ABSOLUTE()`/`MAX()`/`MIN()`。コメントは `/* */`・`//`・`#`。
- 未配置の入力セクション・MEMORY 超過・VMA/LMA の重なり・後ろ向きの `.`・未定義シンボルはエラーになります。

ターゲットごとの約束:

| ターゲット | 固定部分・制約 |
|---|---|
| M33 | SGX ヘッダ 0..83 は固定。入力セクションは 84 以上。読み込みのある断片は VMA==LMA、`.bss` は読み込み像の後ろに 4 バイト整列で置く。`ENTRY` はヘッダの入口へ。`ENTRY(main)` は起動コードを飛ばすので通常は `ENTRY(_sgcc_start)` か指定なし |
| x86 | ファイルは 0x100 から連続。起動コードは必ず 0x100。`.bss` はファイルに出さず起動コードが消す。VMA==LMA、`NOLOAD` 不可 |
| Z80 | 0x0100〜0x0122 の固定部の後ろ（0x0123 以上）に置く。全断片をファイルに出力し、最高番地まで埋め、終端は 0xFE00 以下 |
| 6502/65C02 | 先頭 7 バイト＋起動コードの後ろに置く。番地はロードベースからの相対で、再配置表を新しく作り直す。ファイル 0xFF00 バイト以下、ページ数 255 以下 |
| 6809（素の像） | VMA==LMA。最も低い断片が `$0010` にあれば、`$0000` に `SG6809` の目印と入口を付ける。ほかの番地から始まるときは何も付けず、その番地の中身から出力する。`__stack_top`（既定 `$DF00`）と `__io_base`（既定 `$E000`）を変えられる |
| 6809-os9 | `SECTIONS` は不可。`__stack_size`（既定 2048）だけ変えられる |
| vax / vax-bsd | `SECTIONS` は不可。記号への代入と `ENTRY` だけ。`__stack_size` は `vax` の頭に書く |
| 68000（フラット） | ベクタ表 0x0000〜0x00FF は固定。入力断片は 0x0100 以上。VMA==LMA、`.bss` はファイルに出さず起動コードが 0 埋め。`ENTRY` はベクタ 4、`__stack_top` はベクタ 0 |

未対応: `BYTE`/`SHORT`/`LONG`/`QUAD` データ出力命令、`OVERLAY`、`PHDRS`、`EXTERN`、アーカイブ（静的ライブラリ）入力、孤児セクションの自動配置、前方の `SIZEOF()`/`ADDR()`、細かい `SUBALIGN` など。

---

## 8. グラフィックブリッジ（`<gfx.h>`）

comrun 上で x86・6502・Z80・68000 フラットのプログラムから 320x200x8 のモード 7 画面へ描くための関数です。`#include <gfx.h>` を書くと、各 CPU 向けの呼び出しルーチンとプロトタイプが使えます。`m33-sgx` では同じ関数を SGX API の関数ポインタ（`set_mode`・`bm_vram`・`bm_palette`・`rgb`・`bm_flush`・`ms`・`key`）で直接実行し、実機の RP2350 上でネイティブに動きます。

```c
int gfx_open(void);
void gfx_clear(int color);
void gfx_pixel(int x, int y, int color);
void gfx_line(int x0, int y0, int x1, int y1, int color);
void gfx_fill_rect(int x, int y, int w, int h, int color);
void gfx_palette(int index, int r, int g, int b);
void gfx_present(void);
unsigned long gfx_ms(void);
int gfx_key(void);
unsigned long gfx_checksum(void);
```

- `gfx_open` は成功で 0、失敗で `0xFFFFFFFF` を返します（モード 7 を開き、既定の 256 色パレットを設定）。
- 色は 8 ビットのパレット番号、`gfx_palette` の `r`/`g`/`b` は 0〜255 です。
- `gfx_present` で画面を表示面へ転送します。`gfx_ms` は起動からのミリ秒、`gfx_key` は 1 文字待って EOF・停止で -1 を返します。
- `gfx_checksum` は画面 64,000 バイトの FNV-1a 32 ビットです。共通ベンチマークの画面チェックサムはこの値で確認します。
- 非フラットの 68000 では使えません（コンパイルエラー）。M33 は実機の SGX API（モード 7）を直接使い、x86/6502/Z80/68000 は comrun のブリッジを使います。呼び出しの機械的な約束（割り込み番号・引数並び）は [comrun_guide.md](comrun_guide.md) の 3.2 節を参照してください。

---

## 9. 使い方の例

### 9.1 M33（`.sgx`）を実機で作る

実機の `A:/bin/sgcc.sgx` と `A:/bin/make.sgx`（外部ストレージの bin フォルダ。`A:/bin` はシェルの PATH に入っているので `sgcc`・`make` と名前だけで使えます）を使います。

```c
/* A:/work/hello.c */
#include <stdio.h>

int main(void) {
    printf("Hello from sgcc! %d\n", 6 * 7);
    return 0;
}
```

```text
cd A:/work
sgcc hello.c -o hello.sgx
hello.sgx
```

`make.sgx` を使う場合は次の `Makefile` を置きます。

```make
CC = sgcc
hello.sgx: hello.c
	$(CC) -o hello.sgx hello.c
```

```text
make -f Makefile
```

### 9.2 x86 / 6502 / Z80 / 68000 を comrun で動かす

```text
sgcc --target=x86 --cpu=8086 --fpu=none hello.c -o hello.com
sgcc --target=6502 --cpu=65c02 hello.c -o hello.com
sgcc --target=z80 hello.c -o hello.com
sgcc --target=6809 hello.c -o hello.689
sgcc --target=6809-os9 hello.c -o hello.os9
sgcc --target=vax hello.c -o hello.vax
sgcc --target=vax-bsd hello.c -o hello.out
sgcc --target=68000 hello.c -o hello.bin
sgcc --target=68000-human hello.c -o hello.x
sgcc --target=68000-cpm hello.c -o hello.68k
sgcc --target=68000-os9 hello.c -o hello.os9

comrun hello.com
comrun hello.bin
comrun hello.x
comrun hello.68k
comrun hello.os9
```

### 9.3 リンカースクリプトを使う（68000 フラットの例）

```ld
ENTRY(__start)
MEMORY {
  low  : ORIGIN = 0x00000100, LENGTH = 0x00007F00
  high : ORIGIN = 0x00008000, LENGTH = 0x00010000
}
SECTIONS {
  .text   : { *(.text .text.*) } > low
  .rodata : { *(.rodata .rodata.*) } > low
  .data   : { *(.data .data.*) } > high AT> high
  .bss (NOLOAD) : { *(.bss .bss.*) } > high
  __stack_top = 0x000FF000;
}
```

```text
sgcc --target=68000 -T layout.ld hello.c -o hello.bin
```

---

## 10. 制限・未確認・将来の課題

- **x86**: `.COM`（`--model=tiny` / `-mt`）、DOS MZ `.EXE`（`--model=small|compact|medium|large|huge` / `-ms|-mc|-mm|-ml|-mh` の全 6 メモリモデル）、および 16 ビット Windows 3.x NE `.EXE`/`.DLL`（`--target=x86-ne`、別名 `ne`/`win16`/`win31`、`--model=large|compact|medium|small`、内蔵 `<windows.h>`・`FAR PASCAL`・`CALLBACK`・序数インポート・`WinMain`/`LibMain`+`WEP`・`--disasm` 対応；PE なし）、8086/186/286 およびハードウェア 8087/80287 FPU（`--fpu=8087|287`、`--fpu=none` はソフト浮動小数点）まで対応。386 以降と実物の 8086/80287・実機 Windows 3.x 上での実行は未確認（pcemu / `run_mz` / `run_ne` + `x87_emu.h` で確認）。`medium`/`large`/`huge` は複数コードセグメント（>64KB コード）、`compact`/`large`/`huge` は 4 バイト far ポインタと複数データセグメント・far ヒープ、`huge`（DOS MZ）は単一 >64KB オブジェクトと正規化ポインタ演算に対応します。
- **6502/Z80/68000**: 標準ヘッダ 24 本の全項目を用意し、浮動小数点・`long long`・複素数・可変長引数・`printf`・構造体の値渡しはソフト実行時／各ターゲットの実装で扱えます（6502/Z80 はサイズ上限に注意）。`argc`/`argv`、`malloc` の実体、ファイル I/O は未実装（スタブまたは制限）です。実物の CP/M-65、CP/M-80、OS-9/68K、CP/M-68K、X68000（Human68k）での実行は未確認で、ホストのランナーと comrun で確認しています。
- **M33**: 通常の C プログラムは動きますが、`va_arg(ap, 構造体)` は未対応、`a += b` は左辺を 2 回評価するため副作用のある左辺では結果が異なることがあります。Firmware の `vsnprintf` は小数の表示桁が約 10 桁に制限されます。ホスト版 sgcc を実機用の `.sgx` 生成に使うときは、`sgx_api_t` のオフセット計算のため 32 ビット版で組んでください（実機の `A:/bin/sgcc.sgx` は正しく動作します）。`<iconv.h>` の実装は M33 だけで使え、対応する文字コードは UTF-8・ASCII・Shift_JIS・ISO-2022-JP・EUC-JP・UTF-16LE・UTF-16BE に限ります。
- **AGC**: 実機の ROM 全体（36 バンク、36,864 語）まで。収まらない関数・文字列は自動でバンクに分けます。RAM は大域変数 448 語とスタック 256 語です。`--fmt=vagc` で実機サイズ（73,728 バイト）の像を出します。`--target=agc-64k` は ROM・RAM とも 64K 語に広げた形で、comrun の拡張のエミュレータ用です（実機にはありません。ポインタは 2 語、大域変数と `malloc` は 64K 語の RAM を使います）。1 の補数の機械なので、`int` は -16383〜16383、`unsigned int` は 14 ビット（`UINT_MAX` は 16383）、負の数の `&` などのビット演算は PC と答えが違います（`-2 & 7` は 5）。`float`・`double`・`long long` は使えません。`long` は `int` と同じ 1 語です。1 つの関数の局所変数は `agc` で 250 語、`agc-64k` で 448 語まで、引数は 16 語まで（`agc-64k` のポインタは 1 つで 2 語）で、越えると誤りになります。`agc-64k` のスタックは近い RAM だけにあり、ポインタを `int` に直すと上の語を失います。詳細は `docs/notes/sgcc_agc.md`。
- **共通**: 標準ヘッダ 24 本は C99 の必須項目を全ターゲットで用意しています（非 M33 の `malloc`/`calloc`/`realloc` は 0 を返すスタブ、`free` は何もしないスタブ、ファイル I/O は実行時スタブの制限、16 ビット CPU の `wchar_t` は 16 ビット、`long double` は `double` と同じ）。リンカースクリプトは上記のサブセットだけで、GNU ld の全機能はありません。アーカイブ（静的ライブラリ）には未対応です。複数オブジェクトのリンクは全ターゲットで使えます。リンカは未定義の `__sgcc_*`・`__sgcc_std_*` シンボルを見つけると、必要なソフト実行時を自動で作ってリンクに加えます（x86 の浮動小数点や Z80 の浮動小数点・`long long` など）。

## 11. ソース・試験・ライセンス

- ソース: `apps/sgcc/`（`sgcc_main.c`、`sgcc_pp.c`、`sgcc_lex.c`、`sgcc_type.c`、`sgcc_parse.c`、`sgcc_link.c`、`sgcc_target.c`、`target_m33.c`、`target_x86.c`、`target_6502.c`、`target_z80.c`、`target_68000.c`）。ライセンスは MIT。内蔵 `<iconv.h>` は `apps/sgcc/sgcc_iconv.inc`（`scripts/gen_sgcc_iconv.py` が `sdk/sgx/sgx_iconv.c` と `sdk/sgx/iconv_tables.inc` から作る生成物）で、iconv 部分の出所と条件は `sdk/sgx/ICONV_LICENSES.txt` にあります。
- 主な試験: `scripts/test_sgcc.py`、`scripts/test_sgcc_x86.py`、`scripts/test_sgcc_6502.py`、`scripts/test_sgcc_z80.py`、`scripts/test_sgcc_68000.py`、`scripts/test_sgcc_link.py`、`scripts/test_make.py`、`scripts/test_crossbench.py`、`scripts/test_iconv.py`。
- 設計と記録: `SPEC_sgcc.md`、`docs/notes/sgcc_x86.md`、`docs/notes/sgcc_6502.md`、`docs/notes/sgcc_z80.md`、`docs/notes/sgcc_68000.md`、`docs/notes/sgcc_link.md`、`docs/notes/sgcc_double.md`。
