# sgcc

Standalone multi-target C99 compiler, ELF/binary linker, and disassembler separated from the **sgnano** project.

## Supported Host Platforms

- **sgnano** (`sgcc.sgx` — ARM Cortex-M33 / RP2350B via `arm-none-eabi-gcc`)
- **Linux (POSIX)** (`sgcc` — GCC / Clang)
- **Windows** (`sgcc.exe` — MSVC / MinGW-w64)

## Supported Codegen Targets

- `m33-sgx` (default): ARM Cortex-M33 (ARMv8-M Mainline Thumb-2 + FPv5-SP) -> sgnano `.sgx` / ELF `.o`
- `x86`: Intel 8086 / 186 / 286 (optional 8087/287 FPU) -> DOS `.com` / ELF `.o`
- `6502`: MOS 6502 / WDC 65C02 -> flat binary / CP/M-65 `.com` / ELF `.o`
- `z80`: Zilog Z80 -> CP/M-80 `.com` / ELF `.o`
- `68000`: Motorola 68000 -> flat / Human68k / CP/M-68K / OS-9 / ELF `.o`
- `cray1`: Cray-1 -> `.cry`
- `agc`: Apollo Guidance Computer (Block II) -> `.agc` / `.s`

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
./build/sgcc --target=z80 hello.c -o hello.com
./build/sgcc --target=6502 -c module.c -o module.o
./build/sgcc -d hello.sgx
```

## Directory Layout

- `src/` — Compiler front-end, preprocessor, optimizer, linker, soft-float/VM runtime, target backends (`cray1/`, `disasm/`, `include/`), and platform portability header (`sgcc_compat.h`)
- `sdk/sgx/` — Minimal sgnano SGX ABI headers and SGX cross-build SDK
- `cmake/` — Cross-compilation toolchain file (`arm-none-eabi-sgx.cmake`)
- `tools/` — Code generators (`gen_sgcc_soft_rt.py`, `gen_sgcc_iconv.py`)
- `tests/` — Host unit and compiler test suites
- `docs/` — Specification (`SPEC_sgcc.md`), manual (`sgcc_manual.md`), man pages (`man/`), and design notes (`notes/`)
- `.github/workflows/ci.yml` — CI matrix for Linux, Windows (MSVC & MinGW-w64), and sgnano SGX

## License

MIT License (see `LICENSE` and `LICENSES/ICONV_LICENSES.txt`).
