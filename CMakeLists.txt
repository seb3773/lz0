cmake_minimum_required(VERSION 3.16)
project(lz0 VERSION 0.9.0 LANGUAGES C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

include(GNUInstallDirs)

set(LZ0_SIMD_SRC
    lz0/lz0_simd.c
    lz0/lz0_simd_x86_64.S
    lz0/lz0_simd_arm64.S
    lz0/lz0_simd_riscv64.S
)

add_library(lz0 STATIC
    lz0/lz0_cost.c
    lz0/lz0_find.c
    lz0/lz0_sa.c
    lz0/lz0_bt.c
    lz0/lz0_parse.c
    lz0/lz0_emit.c
    lz0/lz0_decompress.c
    lz0/lz0_compress.c
    lz0/lz0_ultra.c
    ${LZ0_SIMD_SRC}
)
target_include_directories(lz0 PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/lz0>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_definitions(lz0 PUBLIC LZ0_VERSION="${PROJECT_VERSION}")
if(UNIX AND NOT APPLE)
    target_compile_definitions(lz0 PRIVATE _POSIX_C_SOURCE=200809L)
endif()

set(LZ0DEC_SRCS
    lz0/lz0dec_ref.c
    lz0/lz0dec_min.c
)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" AND NOT WIN32 AND NOT APPLE)
    list(APPEND LZ0DEC_SRCS
        lz0/lz0dec_x86_64.S
        lz0/lz0dec_fast_x86_64.S
        lz0/lz0dec_tiny_x86_64.S
        lz0/lz0dec_ultra_tiny_x86_64.S
    )
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    list(APPEND LZ0DEC_SRCS
        lz0/lz0dec_arm64.S
        lz0/lz0dec_fast_arm64.S
        lz0/lz0dec_tiny_arm64.S
        lz0/lz0dec_ultra_tiny_arm64.S
    )
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^riscv64$")
    list(APPEND LZ0DEC_SRCS
        lz0/lz0dec_riscv64.S
        lz0/lz0dec_fast_riscv64.S
        lz0/lz0dec_tiny_riscv64.S
        lz0/lz0dec_ultra_tiny_riscv64.S
    )
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^riscv32")
    list(APPEND LZ0DEC_SRCS
        lz0/lz0dec_tiny_riscv32.S
        lz0/lz0dec_ultra_tiny_riscv32.S
    )
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    list(APPEND LZ0DEC_SRCS
        lz0/lz0dec_tiny_armv6m.S
        lz0/lz0dec_ultra_tiny_armv6m.S
    )
endif()

add_library(lz0dec STATIC ${LZ0DEC_SRCS})
add_library(lz0::lz0 ALIAS lz0)
add_library(lz0::lz0dec ALIAS lz0dec)
target_include_directories(lz0dec PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/lz0>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_definitions(lz0dec PUBLIC LZ0_VERSION="${PROJECT_VERSION}")

add_executable(lz0_cli lz0/lz0_cli.c)
set_target_properties(lz0_cli PROPERTIES OUTPUT_NAME lz0)
target_link_libraries(lz0_cli PRIVATE lz0 lz0dec)

add_executable(lz0dec_cli lz0/lz0dec_cli.c)
set_target_properties(lz0dec_cli PROPERTIES OUTPUT_NAME lz0dec)
target_link_libraries(lz0dec_cli PRIVATE lz0dec)

add_executable(minimal_embed examples/minimal_embed.c)
target_link_libraries(minimal_embed PRIVATE lz0 lz0dec)

enable_testing()
add_test(NAME minimal_embed COMMAND minimal_embed)

include(CMakePackageConfigHelpers)

set(PREFIX "${CMAKE_INSTALL_PREFIX}")
set(LIBDIR "${CMAKE_INSTALL_FULL_LIBDIR}")
set(INCLUDEDIR "${CMAKE_INSTALL_FULL_INCLUDEDIR}")
set(VERSION "${PROJECT_VERSION}")
configure_file(lz0.pc.in "${CMAKE_CURRENT_BINARY_DIR}/lz0.pc" @ONLY)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/lz0Config.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/lz0Config.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/lz0"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/lz0ConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMinorVersion
)

install(TARGETS lz0 lz0dec lz0_cli lz0dec_cli
    EXPORT lz0Targets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(FILES lz0/lz0.h lz0/lz0dec.h lz0/lz0dec_min.h
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/lz0.pc"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig"
)
install(EXPORT lz0Targets
    FILE lz0Targets.cmake
    NAMESPACE lz0::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/lz0"
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/lz0Config.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/lz0ConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/lz0"
)

