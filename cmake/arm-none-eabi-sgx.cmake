# CMake toolchain file for cross-compiling sgcc.sgx for sgnano (RP2350B / ARM Cortex-M33)
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

find_program(ARM_GCC arm-none-eabi-gcc REQUIRED)
find_program(ARM_OBJCOPY arm-none-eabi-objcopy REQUIRED)
find_program(ARM_SIZE arm-none-eabi-size REQUIRED)

set(CMAKE_C_COMPILER ${ARM_GCC})
set(CMAKE_ASM_COMPILER ${ARM_GCC})
set(CMAKE_OBJCOPY ${ARM_OBJCOPY})

set(_M33_FLAGS "-mcpu=cortex-m33 -mthumb -march=armv8-m.main+fp+dsp -mfloat-abi=softfp -mcmse")
set(CMAKE_C_FLAGS_INIT "${_M33_FLAGS}")
set(CMAKE_ASM_FLAGS_INIT "${_M33_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_M33_FLAGS}")

set(SGCC_BUILD_SGX ON CACHE BOOL "Build sgcc.sgx for sgnano" FORCE)
