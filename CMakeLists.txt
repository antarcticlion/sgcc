cmake_minimum_required(VERSION 3.16)
project(sgcc VERSION 0.8.0 LANGUAGES C)

option(SGCC_BUILD_SGX "Build sgcc.sgx for sgnano (RP2350B / ARM Cortex-M33)" OFF)
option(SGCC_SGX_OVERLAY "Split sgcc.sgx: keep backends and headers in sgcc.ovl and load them on demand" ON)
option(SGCC_BUILD_TESTS "Build and register host unit tests" ON)
option(SGCC_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

set(SGCC_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_main.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_pp.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_lex.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_type.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_soft.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_parse.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_target.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_target_defs.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_link.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_m33.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_x86.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_i386.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_x86_64.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_6502.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_z80.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_68000.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_6809.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_vax.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_cray1.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_agc.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_s370.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/target_hitac10.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/cray1/cray1_asm.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/disasm/fdisasm.c
)

set(SGCC_INCLUDES
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/cray1
    ${CMAKE_CURRENT_SOURCE_DIR}/src/disasm
    ${CMAKE_CURRENT_SOURCE_DIR}/src/include
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk/sgx/include
)

function(sgcc_apply_host_flags target)
    set_target_properties(${target} PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
    )
    target_include_directories(${target} PRIVATE ${SGCC_INCLUDES})
    target_compile_definitions(${target} PRIVATE SGCC_HOST_TEST)

    if(MSVC)
        target_compile_definitions(${target} PRIVATE
            _CRT_SECURE_NO_WARNINGS
            _CRT_NONSTDC_NO_DEPRECATE
        )
        target_compile_options(${target} PRIVATE /utf-8 /W3)
    elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra)
        if(SGCC_ENABLE_SANITIZERS)
            target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
endfunction()

if(SGCC_BUILD_SGX)
    enable_language(ASM)
    include(${CMAKE_CURRENT_SOURCE_DIR}/sdk/sgx/sgx.cmake)
    sgx_add_program(sgcc NAME "sgcc" STACK 65536
        SOURCES ${SGCC_SOURCES}
        INCLUDES ${SGCC_INCLUDES}
        DEFINES SGCC_BUILD_SGX SGNANO_SGX
        OPTIONS -DSGX_APP_ABI_MINOR=43 -Os)
    if(SGCC_SGX_OVERLAY)
        # 部品を sgcc.ovl に分ける（tools/sgx_modules.py、src/sgcc_mod.h）。SDK の台本の代わりに、部品の節を足した台本で結ぶ
        set(_ld ${CMAKE_CURRENT_BINARY_DIR}/sgcc_modules.ld)
        set(_tool ${CMAKE_CURRENT_SOURCE_DIR}/tools/sgx_modules.py)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        add_custom_command(OUTPUT ${_ld}
            COMMAND ${Python3_EXECUTABLE} ${_tool} ld ${SGX_SDK_DIR}/sgx.ld ${_ld}
            DEPENDS ${_tool} ${SGX_SDK_DIR}/sgx.ld ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_pp.c)
        add_custom_target(sgcc_modules_ld DEPENDS ${_ld})
        add_dependencies(sgcc sgcc_modules_ld)
        target_sources(sgcc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_mod.c)
        target_compile_definitions(sgcc PRIVATE SGCC_SGX_MODULES)
        get_target_property(_lo sgcc LINK_OPTIONS)
        list(TRANSFORM _lo REPLACE "^-T.*/sgx\\.ld$" "-T${_ld}")
        set_target_properties(sgcc PROPERTIES LINK_OPTIONS "${_lo}")
        foreach(_f fdis_cpu_label fdis_entry_off fdis_decode sgcc_cray1_prepare)
            target_link_options(sgcc PRIVATE -Wl,--wrap=${_f})
        endforeach()
        set_property(TARGET sgcc APPEND PROPERTY LINK_DEPENDS ${_ld} ${_tool})
        add_custom_command(TARGET sgcc POST_BUILD
            COMMAND ${Python3_EXECUTABLE} ${_tool} pack $<TARGET_FILE:sgcc>
                    ${CMAKE_BINARY_DIR}/sgx/sgcc.sgx ${CMAKE_BINARY_DIR}/sgx/sgcc.ovl
            BYPRODUCTS ${CMAKE_BINARY_DIR}/sgx/sgcc.ovl
            COMMENT "SGX: sgcc.ovl")
    endif()
else()
    add_executable(sgcc ${SGCC_SOURCES})
    sgcc_apply_host_flags(sgcc)

    find_library(MATH_LIBRARY m)
    if(MATH_LIBRARY)
        target_link_libraries(sgcc PRIVATE ${MATH_LIBRARY})
    endif()

    install(TARGETS sgcc RUNTIME DESTINATION bin)
    if(UNIX)
        install(FILES docs/man/en/sgcc.1 DESTINATION share/man/man1)
        install(FILES docs/man/ja/sgcc.1 DESTINATION share/man/ja/man1)
    endif()

    if(SGCC_BUILD_TESTS)
        enable_testing()

        add_executable(test_link_unit
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_link_unit.c
            ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_link.c
            ${CMAKE_CURRENT_SOURCE_DIR}/src/sgcc_pp.c
            ${CMAKE_CURRENT_SOURCE_DIR}/src/disasm/fdisasm.c
        )
        sgcc_apply_host_flags(test_link_unit)
        target_compile_definitions(test_link_unit PRIVATE SGCC_PLAIN_ALLOC)
        add_test(NAME test_link_unit COMMAND test_link_unit)

        find_package(Python3 COMPONENTS Interpreter)
        if(Python3_FOUND)
            add_test(
                NAME test_sgcc
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_x86_models
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_x86_models.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_x86_ne
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_x86_ne.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_x86_fpu
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_x86_fpu.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_necv
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_necv.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_i386
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_i386.py
                        --sgcc $<TARGET_FILE:sgcc> --part base
            )
            add_test(
                NAME test_sgcc_i386_vendor
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_i386.py
                        --sgcc $<TARGET_FILE:sgcc> --part vendor
            )
            add_test(
                NAME test_sgcc_x86_64
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_x86_64.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_6809
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_6809.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_vax
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_vax.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_s370_os
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_s370_os.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_agc
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_agc.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_stdin
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_stdin.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            add_test(
                NAME test_sgcc_regress
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgcc_regress.py
                        --sgcc $<TARGET_FILE:sgcc>
            )
            # Windows の Python は、標準では UTF-8 で読み書きしない
            set_tests_properties(test_sgcc test_sgcc_x86_models test_sgcc_x86_ne test_sgcc_x86_fpu test_sgcc_necv
                test_sgcc_i386 test_sgcc_i386_vendor test_sgcc_x86_64 test_sgcc_6809 test_sgcc_vax test_sgcc_s370_os test_sgcc_agc test_sgcc_regress
                PROPERTIES ENVIRONMENT PYTHONUTF8=1)
        endif()
    endif()
endif()
