# sgcc

Standalone multi-target C99 compiler, ELF/binary linker, and disassembler separated from the **sgnano** project.

## Supported Host Platforms

- **sgnano** (`sgcc.sgx` + `sgcc.ovl` — ARM Cortex-M33 / RP2350B via `arm-none-eabi-gcc`)
- **Linux (POSIX)** (`sgcc` — GCC / Clang)
- **Windows** (`sgcc.exe` — MSVC / MinGW-w64)

## Supported Codegen Targets

- `m33-sgx` (default): ARM Cortex-M33 (ARMv8-M Mainline Thumb-2 + FPv5-SP) -> sgnano `.sgx` / ELF `.o`
- `x86`: Intel 8086 / 186 / 286 (optional 8087/287 FPU) -> DOS `.com` (tiny model) / ELF `.o`
  - `--cpu=v20|v30|v25|v35|v33|v53` on every `x86*` target: NEC V series (186 + bit, nibble and packed-BCD, bit-field instructions; built-in `<necv.h>`). `BRKEM` is V20/V30 only, `BRKXA`/`RETXA` V33/V53 only, `STOP`/`FINT`/`RETRBI`/`MOVSPA` V25/V35 only
- `x86-exe`: Intel 8086 / 186 / 286 -> DOS MZ `.exe` (all 16-bit memory models: `--model=small|compact|medium|large|huge` / `-ms|-mc|-mm|-ml|-mh`; `--model=tiny` / `-mt` selects `.com`)
- `x86-ne`: Intel 8086 / 186 / 286 -> 16-bit Windows 3.x NE `.exe` / `.dll` (aliases: `ne`, `win16`, `win31`; `--model=large|compact|medium|small`, built-in `<windows.h>`, `WINAPI`/`FAR PASCAL`, `CALLBACK` DGROUP prologue, ordinal imports, `GlobalAlloc`/`LocalAlloc` heap)
- `i386`: Intel 80386 + 80387 FPU (32-bit ILP32, `--fpu=387` default or `--fpu=none`) -> Linux static ELF32 executable / ELF32 `.o` (`-c`) / flat binary (`--fmt=flat` / `-T`) (aliases: `386`, `80386`, `x86-32`, `ia32`, `i386-elf`, `i386-linux`)
- `i386-pe`: Intel 80386 + 80387 FPU -> 32-bit Windows PE32 `.exe` / `.dll` (aliases: `pe`, `pe32`, `win32`, `i386-win32`; built-in Win32 `<windows.h>`, `stdcall`/`WINAPI`/`CALLBACK`, `EXPORT`/`dllexport`, `.idata` IAT, `.edata`, `.reloc` base relocations)
- `i386-dos32`: Intel 80386 + 80387 FPU -> DOS/4GW & DOS/32A Linear Executable `LE` `.exe` (aliases: `dos32`, `dos4gw`, `dos32a`, `i386-le`, `le`; 4KB pages, LE Fixup Table, `INT 21h` runtime & 32-bit heap)
- `i486` / `i486-pe` / `i486-dos32`: Intel 80486 + integrated 486 FPU (or `--cpu=486|486dx|486sx` on `i386*`, `--fpu=486|487|none`; `BSWAP`, `LOCK XADD`, `LOCK CMPXCHG`, 16-byte cache-line alignment, LE `cpu_type=3`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `i586` / `i586-pe` / `i586-dos32`: Intel Pentium (P5) + FPU (aliases: `586`, `pentium`, `p5`; `RDTSC`, `CPUID` / `<cpuid.h>`, `LOCK CMPXCHG8B`, LE `cpu_type=4`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `pentium-mmx` / `pentium-mmx-pe` / `pentium-mmx-dos32`: Intel Pentium MMX (P55C) + FPU + MMX SIMD (aliases: `i586-mmx`, `mmx`, `p55c`; built-in `<mmintrin.h>`, `MOVQ`/`MOVD`/`EMMS`, packed saturating arithmetic/multiply-add/pack/unpack/shift/compare) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `i686` / `i686-pe` / `i686-dos32`: Intel Pentium Pro (P6) + P6 FPU (aliases: `686`, `pentiumpro`, `pentium-pro`, `ppro`, `p6`; branchless `CMOVcc`, direct-EFLAGS `FUCOMIP`, `RDPMC`/`SYSENTER`/`SYSEXIT`/`UD2`, LE `cpu_type=5`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `pentium2` / `pentium2-pe` / `pentium2-dos32`: Intel Pentium II (P6 + MMX) (aliases: `pentium-ii`, `p2`, `pii`; P6 `CMOVcc`/`FUCOMIP` + `<mmintrin.h>` MMX SIMD) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `pentium3` / `pentium3-pe` / `pentium3-dos32`: Intel Pentium III (P6 + MMX + SSE) (aliases: `pentium-iii`, `p3`, `piii`, `sse`; built-in `<xmmintrin.h>`, 128-bit 4×float SSE1 packed/scalar SIMD + SSE-MMX integer extensions, `SFENCE`, `PREFETCHT0..NTA`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `k6-2` / `k6-2-pe` / `k6-2-dos32`: AMD K6-2 (P5 + FPU + MMX + 3DNow!) (aliases: `k62`, `amd-k6-2`, `3dnow`; built-in `<mm3dnow.h>`, 21 3DNow! SIMD instructions, `FEMMS`, `PREFETCH`/`PREFETCHW`, `SYSCALL`/`SYSRET`; strictly P5-safe without P6 `CMOV`/`FUCOMIP`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `k6-2+` / `k6-2+-pe` / `k6-2+-dos32`: AMD K6-2+ (P5 + FPU + MMX + 3DNow!+) (aliases: `k62+`, `k6-2plus`, `3dnow+`; adds Enhanced 3DNow!+ `PF2IW`, `PI2FW`, `PFNACC`, `PFPNACC`, `PSWAPD`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `k6-3` / `k6-3-pe` / `k6-3-dos32`: AMD K6-III (P5 + FPU + MMX + 3DNow!; `--cpu=k6-3+` enables K6-III+ 3DNow!+) (aliases: `k63`, `k6-iii`, `amd-k6-3`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `ct386` / `ct386-pe` / `ct386-dos32`: Chips and Technologies Super386 38600/38605 (386 + FPU) (aliases: `super386`, `ct-386`; built-in `<ct386.h>`, `SCALL` with its vector numbers, SuperState V `SRET`/`SRESUME`/`SVECTOR`; the other SuperState V opcodes as inline-asm mnemonics) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `ibm386slc` / `ibm486slc2` (+ `-pe` / `-dos32`): IBM 386SLC, 486SLC2 and Blue Lightning (`--cpu=bluelightning`) (aliases: `386slc`, `486slc2`, `bluelightning`; built-in `<ibmslc.h>`, `RDMSR`/`WRMSR` for MSR 1000h-1002h/1004h, `INVD`/`WBINVD`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `cyrix-mii` / `cyrix-mii-pe` / `cyrix-mii-dos32`: Cyrix 6x86MX / MII (P6 `CMOVcc` + MMX) (aliases: `6x86mx`, `mii`, `m2`; built-in `<cyrixmmx.h>`, 12 EMMI instructions, `SMINT`/`RDSHR`/`WRSHR`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `via-c3` / `via-c7` / `via-nano` (+ `-pe` / `-dos32`): VIA C3 (Nehemiah and later) / C7 / Nano (P6 + MMX + SSE) (aliases: `nehemiah`, `esther`, `isaiah`; built-in `<viapadlock.h>`, PadLock `XSTORE` and AES `XCRYPT*`; C7/Nano add AES-CTR, `XSHA1`/`XSHA256`, `MONTMUL`; C3 only: `ALTINST` jump) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `kaixian` / `kaixian-pe` / `kaixian-dos32`: Zhaoxin KaiXian (P6 + MMX + SSE, 32-bit code) (aliases: `zhaoxin`, `kx5000`, `kx6000`, `kx7000`; built-in `<zhaoxingmi.h>`, all of `<viapadlock.h>` plus SM2/SM3/SM4 GMI, `XSHA384`/`XSHA512`, `MONTMUL2`, `XMODEXP`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `athlon` / `athlon-xp` (+ `-pe` / `-dos32`): AMD K7 (P6 + MMX + MMX extensions + 3DNow!+; `athlon-xp` adds SSE) (aliases: `k7`, `duron`, `athlon-mp`, ...) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `pentium4` / `prescott` (+ `-pe` / `-dos32`): Intel Pentium 4, 32-bit (P6 + MMX + SSE + SSE2; `prescott` adds SSE3) (aliases: `p4`, `willamette`, `northwood`, `pentium-m`; `yonah`, `core-duo`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- x86-64 (each also as `-pe`) -> Linux static ELF64 / ELF64 `.o` (linkable with gcc `.o`) / Windows PE32+ `.exe` / `.dll`:
  - `x86-64` (baseline, SSE2; aliases `amd64`, `x86_64`), `x86-64-v2`
  - AMD: `athlon64` (K8, 3DNow!+; `--cpu=athlon64-sse3`), `k10` (SSE3, SSE4a, POPCNT, LZCNT), `bobcat`, `bdver1`
  - Intel: `nocona` (SSE3), `core2` (SSSE3), `penryn` (SSE4.1), `nehalem` (SSE4.2, POPCNT), `westmere` (AES, PCLMULQDQ)
- `6502`: MOS 6502 / WDC 65C02 -> flat binary / CP/M-65 `.com` / ELF `.o`
- `z80`: Zilog Z80 -> CP/M-80 `.com` / ELF `.o`
- `68000`: Motorola 68000 -> flat / Human68k / CP/M-68K / OS-9 / ELF `.o`
- `6809`: Motorola MC6809 -> flat image `.689` at `$0000` (`SG6809` header, 8-byte console I/O block at `$E000`) / `.s` / ELF `.o`; `6809-os9`: OS-9/6809 program module `.os9` (position independent, reentrant; arguments, heap and file I/O) (aliases: `mc6809`, `6809e`, `6309`; `os9-6809`, `coco-os9`)
- `vax`: DEC VAX (MicroVAX subset, hardware F/D_floating) -> flat image `.vax` (`SGVAX` header, loaded at `0x1000`) / `.s` / ELF `.o`; `vax-bsd`: 4.3BSD `a.out` (demand-paged `0413`, or `0407` with `--fmt=omagic`) (aliases: `microvax`, `vax-11`; `vax-43bsd`, `vax-aout`)
- `cray1`: Cray-1 (native LP64 backend + C99 standard library) -> `.cry` / `.s`
- `agc`: Apollo Guidance Computer Block II (full 36-bank 36,864-word ROM, `--fmt=flat|vagc`, standard library & `<agc.h>`) -> `.agc` / `.s`
- `agc-64k`: Extended 64K-word AGC emulator target (64 ROM banks, 256 RAM banks, 2-word data pointers) -> `.agc` / `.s`
- `hitac10`: Hitachi HITAC 10 (16-bit 32KW/64KB, big-endian H10X, `--cpu=ext|basic`) -> `.bin` / `.asm` / ELF `.o`

## Building

### Linux (POSIX)

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Or using CMake presets:

```bash
cmake --preset linux-release
cmake --build --preset linux-release -j
ctest --preset linux-release
```

With AddressSanitizer + UndefinedBehaviorSanitizer:

```bash
cmake --preset linux-debug-asan
cmake --build --preset linux-debug-asan -j
ctest --preset linux-debug-asan
```

### Windows (MSVC / MinGW-w64)

MSVC (Visual Studio 2019 16.8+ / Visual Studio 2022):

```powershell
cmake --preset windows-msvc
cmake --build --preset windows-msvc --parallel
ctest --preset windows-msvc
```

MinGW-w64:

```powershell
cmake -B build/windows-mingw -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build/windows-mingw -j
ctest --test-dir build/windows-mingw --output-on-failure
```

### sgnano (`sgcc.sgx`)

Requires `arm-none-eabi-gcc` and `python3`:

```bash
cmake --preset sgnano-sgx
cmake --build --preset sgnano-sgx -j
```

Output: `build/sgnano-sgx/sgx/sgcc.sgx` and `build/sgnano-sgx/sgx/sgcc.ovl`. Copy **both** files to the same folder
(for example `A:/bin`); they must come from the same build.

`sgcc.sgx` is the part that stays in memory. The code generators, the disassembler, the built-in headers and the runtime
sources are in `sgcc.ovl` and are loaded into PSRAM only when they are needed. Configure with `-DSGCC_SGX_OVERLAY=OFF` to
get one large `sgcc.sgx` instead. Linux and Windows builds are always a single file.

To run `sgcc.sgx` under QEMU and compare it with a host build (needs `qemu-system-arm`):

```bash
python3 tests/sgx/test_sgx.py build/sgnano-sgx/sgx/sgcc.sgx build/linux-release/sgcc
```

## Usage

```bash
./build/sgcc --list-targets
./build/sgcc --version
./build/sgcc hello.c -o hello.sgx
./build/sgcc --target=x86 hello.c -o hello.com
./build/sgcc --target=x86 --model=small hello.c -o hello.exe
./build/sgcc --target=x86 --model=large hello.c -o hello_l.exe
./build/sgcc --target=x86 --model=huge hello.c -o hello_h.exe
./build/sgcc --target=x86-ne winapp.c -o winapp.exe
./build/sgcc --target=i386 hello.c -o hello
./build/sgcc --target=i386-pe win32app.c -o win32app.exe
./build/sgcc --target=i386-dos32 dosapp.c -o dosapp.exe
./build/sgcc --target=i486 hello.c -o hello486
./build/sgcc --target=pentium-mmx simd.c -o simd_mmx
./build/sgcc --target=i686 hello.c -o hello686
./build/sgcc --target=pentium3 sse.c -o sse_p3
./build/sgcc --target=k6-2 simd3d.c -o simd_k62
./build/sgcc --target=k6-2+ simd3dplus.c -o simd_k62p
./build/sgcc --target=x86-exe --cpu=v30 necapp.c -o necapp.exe
./build/sgcc --target=via-c7 aes.c -o aes_c7
./build/sgcc --target=kaixian-pe sm4.c -o sm4.exe
./build/sgcc --target=pentium4 sse2.c -o sse2_p4
./build/sgcc --target=athlon64 hello.c -o hello64
./build/sgcc --target=x86-64-v2-pe win64app.c -o win64app.exe
./build/sgcc --disasm --target=ct386 ssv.exe    # executables carry no CPU tag: name it to decode vendor opcodes
./build/sgcc --target=z80 hello.c -o hello.com
./build/sgcc --target=6502 -c module.c -o module.o
./build/sgcc --target=6809 hello.c -o hello.689
./build/sgcc --target=6809-os9 hello.c -o hello.os9
./build/sgcc --target=vax hello.c -o hello.vax
./build/sgcc --target=vax-bsd hello.c -o hello.out
./build/sgcc --target=cray1 hello.c -o hello.cry
./build/sgcc --target=agc hello.c -o hello.agc
./build/sgcc --target=hitac10 hello.c -o hello.bin
./build/sgcc -d hello.sgx
```

## Directory Layout

- `src/` — Compiler front-end, preprocessor, optimizer, linker, soft-float/VM runtime, target backends (`cray1/`, `disasm/`, `include/`), and platform portability header (`sgcc_compat.h`)
- `sdk/sgx/` — Minimal sgnano SGX ABI headers and SGX cross-build SDK
- `cmake/` — Cross-compilation toolchain file (`arm-none-eabi-sgx.cmake`)
- `tools/` — Code generators (`gen_sgcc_soft_rt.py`, `gen_sgcc_iconv.py`, `gen_cray1_libc.py`)
- `tests/` — Host unit and compiler test suites (`hwtest/run_mz.c` DOS MZ, `hwtest/run_ne.c` Win16 NE, `hwtest/run_6809.c` MC6809 flat / OS-9, `hwtest/vaxrun/` VAX flat / a.out from sgnano_vax, and `hwtest/run_pe32.c` Win32 PE32 / DOS32 LE test runners)
- `docs/` — Specification (`SPEC_sgcc.md`), manual (`sgcc_manual.md`), man pages (`man/`), and design notes (`notes/`)
- `.github/workflows/ci.yml` — CI matrix for Linux, Windows (MSVC & MinGW-w64), and sgnano SGX

## License

MIT License (see `LICENSE` and `LICENSES/ICONV_LICENSES.txt`).
