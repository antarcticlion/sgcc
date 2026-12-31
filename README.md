# sgcc

Standalone multi-target C99 compiler, ELF/binary linker, and disassembler separated from the **sgnano** project.

## Supported Host Platforms

- **sgnano** (`sgcc.sgx` — ARM Cortex-M33 / RP2350B via `arm-none-eabi-gcc`)
- **Linux (POSIX)** (`sgcc` — GCC / Clang)
- **Windows** (`sgcc.exe` — MSVC / MinGW-w64)

## Supported Codegen Targets

- `m33-sgx` (default): ARM Cortex-M33 (ARMv8-M Mainline Thumb-2 + FPv5-SP) -> sgnano `.sgx` / ELF `.o`
- `x86`: Intel 8086 / 186 / 286 (optional 8087/287 FPU) -> DOS `.com` (tiny model) / ELF `.o`
- `x86-exe`: Intel 8086 / 186 / 286 -> DOS MZ `.exe` (all 16-bit memory models: `--model=small|compact|medium|large|huge` / `-ms|-mc|-mm|-ml|-mh`; `--model=tiny` / `-mt` selects `.com`)
- `x86-ne`: Intel 8086 / 186 / 286 -> 16-bit Windows 3.x NE `.exe` / `.dll` (aliases: `ne`, `win16`, `win31`; `--model=large|compact|medium|small`, built-in `<windows.h>`, `WINAPI`/`FAR PASCAL`, `CALLBACK` DGROUP prologue, ordinal imports, `GlobalAlloc`/`LocalAlloc` heap)
- `i386`: Intel 80386 + 80387 FPU (32-bit ILP32, `--fpu=387` default or `--fpu=none`) -> Linux static ELF32 executable / ELF32 `.o` (`-c`) / flat binary (`--fmt=flat` / `-T`) (aliases: `386`, `80386`, `x86-32`, `ia32`, `i386-elf`, `i386-linux`)
- `i386-pe`: Intel 80386 + 80387 FPU -> 32-bit Windows PE32 `.exe` / `.dll` (aliases: `pe`, `pe32`, `win32`, `i386-win32`; built-in Win32 `<windows.h>`, `stdcall`/`WINAPI`/`CALLBACK`, `EXPORT`/`dllexport`, `.idata` IAT, `.edata`, `.reloc` base relocations)
- `i386-dos32`: Intel 80386 + 80387 FPU -> DOS/4GW & DOS/32A Linear Executable `LE` `.exe` (aliases: `dos32`, `dos4gw`, `dos32a`, `i386-le`, `le`; 4KB pages, LE Fixup Table, `INT 21h` runtime & 32-bit heap)
- `i486` / `i486-pe` / `i486-dos32`: Intel 80486 + integrated 486 FPU (or `--cpu=486|486dx|486sx` on `i386*`, `--fpu=486|487|none`; `BSWAP`, `LOCK XADD`, `LOCK CMPXCHG`, 16-byte cache-line alignment, LE `cpu_type=3`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `i586` / `i586-pe` / `i586-dos32`: Intel Pentium (P5) + FPU (aliases: `586`, `pentium`, `p5`; `RDTSC`, `CPUID` / `<cpuid.h>`, `LOCK CMPXCHG8B`, LE `cpu_type=4`) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `pentium-mmx` / `pentium-mmx-pe` / `pentium-mmx-dos32`: Intel Pentium MMX (P55C) + FPU + MMX SIMD (aliases: `i586-mmx`, `mmx`, `p55c`; built-in `<mmintrin.h>`, `MOVQ`/`MOVD`/`EMMS`, packed saturating arithmetic/multiply-add/pack/unpack/shift/compare) -> Linux ELF32 / flat / Win32 PE32 / DOS32 LE
- `6502`: MOS 6502 / WDC 65C02 -> flat binary / CP/M-65 `.com` / ELF `.o`
- `z80`: Zilog Z80 -> CP/M-80 `.com` / ELF `.o`
- `68000`: Motorola 68000 -> flat / Human68k / CP/M-68K / OS-9 / ELF `.o`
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

Output: `build/sgnano-sgx/sgx/sgcc.sgx` and `build/sgnano-sgx/sgx/sgcc.elf`.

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
./build/sgcc --target=z80 hello.c -o hello.com
./build/sgcc --target=6502 -c module.c -o module.o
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
- `tests/` — Host unit and compiler test suites (`hwtest/run_mz.c` DOS MZ, `hwtest/run_ne.c` Win16 NE, and `hwtest/run_pe32.c` Win32 PE32 / DOS32 LE test runners)
- `docs/` — Specification (`SPEC_sgcc.md`), manual (`sgcc_manual.md`), man pages (`man/`), and design notes (`notes/`)
- `.github/workflows/ci.yml` — CI matrix for Linux, Windows (MSVC & MinGW-w64), and sgnano SGX

## License

MIT License (see `LICENSE` and `LICENSES/ICONV_LICENSES.txt`).
