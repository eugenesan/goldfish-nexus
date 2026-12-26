cmake_minimum_required(VERSION 3.16)
project(goldfish_nexus C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(FW_DIR "${ROOT_DIR}/goldfish/firmware")
if(NOT EXISTS "${FW_DIR}/platformio.ini")
  message(FATAL_ERROR "Goldfish firmware submodule not initialized (${FW_DIR}/platformio.ini missing). Run scripts/setup-upstream.sh")
endif()
set(COMP_DIR "${ROOT_DIR}/components")
set(NEXUS_DIR "${COMP_DIR}/nexus5")
set(GOLDFISH_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(CAMERA_DIR "${COMP_DIR}/camera")

find_program(GIT_EXECUTABLE git)
set(GF_VERSION "nexus5-dev")
set(GF_COMMIT "")
if(GIT_EXECUTABLE)
  # Display both the release tag and short commit, e.g. v0.6.0-rc0+4 /
  # b57c398+; keep each short enough for the About page.
  execute_process(
    COMMAND ${GIT_EXECUTABLE} -C "${ROOT_DIR}" describe --tags --long --always
            --match "v*" --match "[0-9]*"
    OUTPUT_VARIABLE _gf_describe
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _gf_describe_rc
    ERROR_QUIET)
  if(_gf_describe_rc EQUAL 0 AND _gf_describe MATCHES "^(.+)-([0-9]+)-g([0-9a-fA-F]+)$")
    set(GF_VERSION "${CMAKE_MATCH_1}")
    if(NOT CMAKE_MATCH_2 STREQUAL "0")
      string(APPEND GF_VERSION "+${CMAKE_MATCH_2}")
    endif()
    set(GF_COMMIT "${CMAKE_MATCH_3}")
  elseif(_gf_describe MATCHES "^([0-9a-fA-F]+)$")
    set(GF_VERSION "dev")
    set(GF_COMMIT "${CMAKE_MATCH_1}")
  elseif(_gf_describe)
    set(GF_VERSION "${_gf_describe}")
  endif()
  if(NOT GF_COMMIT)
    execute_process(
      COMMAND ${GIT_EXECUTABLE} -C "${ROOT_DIR}" rev-parse --short=7 HEAD
      OUTPUT_VARIABLE GF_COMMIT
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET)
  endif()
  if(GF_COMMIT)
    execute_process(
      COMMAND ${GIT_EXECUTABLE} -C "${ROOT_DIR}" status --porcelain --untracked-files=no
      OUTPUT_VARIABLE _gf_dirty
      ERROR_QUIET)
    if(_gf_dirty)
      string(APPEND GF_COMMIT "+")
    endif()
  endif()
endif()
if(NOT GF_VERSION)
  set(GF_VERSION "nexus5-dev")
endif()
set(GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
file(MAKE_DIRECTORY "${GEN_DIR}")
file(WRITE "${GEN_DIR}/version.h"
  "#pragma once\n#define FW_VERSION \"${GF_VERSION}\"\n#define FW_COMMIT \"${GF_COMMIT}\"\n")

option(GOLDFISH_BARE_INIT "Run as PID 1 on a bare kernel" OFF)
option(GOLDFISH_BARE_SHELL "Serial dev shell in bare builds" ON)

set(LVGL_DIR "$ENV{GOLDFISH_NEXUS_LVGL_DIR}" CACHE PATH "LVGL 9.2.2 source")
if(NOT LVGL_DIR)
  set(LVGL_DIR "${ROOT_DIR}/artifacts/deps/lvgl-9.2.2")
endif()
if(NOT EXISTS "${LVGL_DIR}/src/lvgl.h")
  message(FATAL_ERROR "LVGL not found at ${LVGL_DIR}. Run scripts/build-deps.sh.")
endif()

set(WALLY_DIR "$ENV{GOLDFISH_NEXUS_LIBWALLY_DIR}" CACHE PATH "libwally-core source")
if(NOT WALLY_DIR)
  set(WALLY_DIR "${ROOT_DIR}/artifacts/deps/libwally-core")
endif()
if(NOT EXISTS "${WALLY_DIR}/src/amalgamation/combined.c")
  message(FATAL_ERROR "libwally-core not found at ${WALLY_DIR}. Run scripts/build-deps.sh.")
endif()

set(MBEDTLS_ROOT "$ENV{GOLDFISH_NEXUS_MBEDTLS_ARM}" CACHE PATH "ARM mbedTLS install prefix")
if(NOT MBEDTLS_ROOT)
  set(MBEDTLS_ROOT "$ENV{GOLDFISH_NEXUS_DEPS}/mbedtls-armhf")
endif()
if(NOT MBEDTLS_ROOT)
  set(MBEDTLS_ROOT "/tmp/goldfish-nexus/artifacts/deps/mbedtls-armhf")
endif()
foreach(_lib mbedcrypto mbedtls mbedx509)
  if(EXISTS "${MBEDTLS_ROOT}/lib/lib${_lib}.a")
    set(_MBED_${_lib}_LIB "${MBEDTLS_ROOT}/lib/lib${_lib}.a")
  endif()
endforeach()
if(NOT EXISTS "${MBEDTLS_ROOT}/include/mbedtls/sha256.h" OR NOT _MBED_mbedcrypto_LIB)
  message(FATAL_ERROR "ARM mbedTLS not found under ${MBEDTLS_ROOT}. Run scripts/build-deps.sh.")
endif()
find_package(Threads REQUIRED)

# ---- LVGL 9.2.2 ---------------------------------------------------------
file(GLOB_RECURSE LVGL_SOURCES "${LVGL_DIR}/src/*.c")
add_library(lvgl STATIC ${LVGL_SOURCES})
target_include_directories(lvgl PUBLIC "${LVGL_DIR}" "${LVGL_DIR}/src")
target_include_directories(lvgl PRIVATE "${NEXUS_DIR}")
target_compile_definitions(lvgl PRIVATE LV_CONF_INCLUDE_SIMPLE)
target_compile_options(lvgl PRIVATE -O2 -ffunction-sections -fdata-sections)
target_link_libraries(lvgl PUBLIC m)

# ---- application sources ------------------------------------------------
file(GLOB APP_SOURCES "${FW_DIR}/src/app/*.cpp" "${FW_DIR}/src/app/*.c")
file(GLOB APP_FONT_SOURCES "${FW_DIR}/src/app/fonts/*.c")
file(GLOB APP_IMAGE_SOURCES "${FW_DIR}/src/app/images/*.c")
file(GLOB QUIRC_SOURCES "${FW_DIR}/lib/quirc/src/*.c")
file(GLOB CAMERA_SOURCES "${CAMERA_DIR}/*.c")
# Linux 7.3 uses the mainline V4L2 camd backend.
list(FILTER CAMERA_SOURCES EXCLUDE REGEX "/camd_v4l2\\.c$")
list(APPEND CAMERA_SOURCES "${CAMERA_DIR}/camd_v4l2.c")
set_source_files_properties(
  "${CAMERA_DIR}/camd.c"
  PROPERTIES COMPILE_DEFINITIONS "main=camd_main;KRUX_RELEASE=1")
set_source_files_properties(
  "${CAMERA_DIR}/camd_v4l2.c"
  PROPERTIES COMPILE_DEFINITIONS "CAMD_V4L2")

add_executable(goldfish-nexus
  ${APP_SOURCES}
  ${APP_FONT_SOURCES}
  ${APP_IMAGE_SOURCES}
  ${QUIRC_SOURCES}
  "${WALLY_DIR}/src/amalgamation/combined.c"
  ${COMP_DIR}/seedkeeper/seedkeeper.c
  ${COMP_DIR}/seedkeeper/seedkeeper_ecdh.c
  ${COMP_DIR}/nfc/nfc.c
  ${COMP_DIR}/nfc/nfc_bcm2079x.c
  ${COMP_DIR}/nfc/nfc_nci.c
  ${GOLDFISH_DIR}/main_goldfish.cpp
  ${GOLDFISH_DIR}/platform_goldfish.cpp
  $<$<BOOL:${GOLDFISH_BARE_SHELL}>:${GOLDFISH_DIR}/selftest_goldfish.cpp>
  ${COMP_DIR}/nexus5/bsp_nexus5.c
  ${COMP_DIR}/nexus5/bare_init.c
  ${COMP_DIR}/nexus5/device_verify.c
  ${CAMERA_SOURCES}
)

target_include_directories(goldfish-nexus PRIVATE
  "${GEN_DIR}"
  "${NEXUS_DIR}"
  "${NEXUS_DIR}/include"
  "${COMP_DIR}/seedkeeper"
  "${COMP_DIR}/nfc"
  "${COMP_DIR}/goldfish"
  "${CAMERA_DIR}"
  "${FW_DIR}/src/app"
  "${FW_DIR}/lib/wally/config"
  "${FW_DIR}/lib/quirc/src"
  "${WALLY_DIR}"
  "${WALLY_DIR}/include"
  "${WALLY_DIR}/src"
  "${WALLY_DIR}/src/ccan"
  "${WALLY_DIR}/src/secp256k1/include"
  "${MBEDTLS_ROOT}/include"
  "${LVGL_DIR}"
  "${LVGL_DIR}/src"
)

target_compile_definitions(goldfish-nexus PRIVATE
  LV_CONF_INCLUDE_SIMPLE
  GOLDFISH_USE_PSA=1
  GOLDFISH_NEXUS_TARGET=1
  KERN_NFC_BACKEND_BCM2079X=1
  SEEDKEEPER_SECURE_CHANNEL=1
  KERN_CAMERA_IN_PROCESS=1
  BUILD_MINIMAL=1
  WALLY_ABI_NO_ELEMENTS=1
  HAVE_GETRANDOM=0
  $<$<BOOL:${GOLDFISH_BARE_INIT}>:GOLDFISH_BARE_INIT=1>
  $<$<AND:$<BOOL:${GOLDFISH_BARE_INIT}>,$<BOOL:${GOLDFISH_BARE_SHELL}>>:GOLDFISH_BARE_SHELL=1>
  CAMD_V4L2=1
)

# libwally-core f7b0a15's ARM NEON scrypt is rejected by current GCC
# (uint8x16_t assigned to uint32x4_t); use the portable C scrypt instead.
set_source_files_properties(
  "${WALLY_DIR}/src/amalgamation/combined.c"
  PROPERTIES COMPILE_OPTIONS "-U__ARM_NEON;-U__ARM_NEON__;-Wno-error=maybe-uninitialized;-Wno-error=array-parameter")

target_compile_options(goldfish-nexus PRIVATE
  -O2 -ffunction-sections -fdata-sections
  $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
  $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
  -Wall -Wextra -Wno-unused-parameter -Wno-unused-function
  -Wno-sign-compare -Wno-missing-field-initializers
  -fstack-protector-strong -D_FORTIFY_SOURCE=2
  -fsingle-precision-constant
)

# quirc's vendored build flags (firmware/lib/quirc/library.json)
set_source_files_properties(${QUIRC_SOURCES} PROPERTIES COMPILE_OPTIONS
  "-DQUIRC_MAX_REGIONS=254;-DQUIRC_FLOAT_TYPE=float;-DQUIRC_USE_TGMATH;-fsingle-precision-constant")

target_link_libraries(goldfish-nexus PRIVATE
  lvgl
  ${_MBED_mbedcrypto_LIB}
  Threads::Threads
  m
)
if(GOLDFISH_BARE_SHELL)
  # Busybox shell applets need no extra libs; the native shell is in bare_init.c.
endif()

set_target_properties(goldfish-nexus PROPERTIES
  OUTPUT_NAME goldfish-nexus
  LINK_FLAGS "-static -Wl,--gc-sections"
)

# Standalone reboot-to-bootloader helper for the dev shell.
add_executable(reboot-bootloader "${NEXUS_DIR}/reboot_bootloader.c")
set_target_properties(reboot-bootloader PROPERTIES
  OUTPUT_NAME reboot-bootloader
  LINK_FLAGS "-static"
)
