# Copyright (c) 2024, The Monero Project
#
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without modification, are
# permitted provided that the following conditions are met:
#
# 1. Redistributions of source code must retain the above copyright notice, this list of
#    conditions and the following disclaimer.
#
# 2. Redistributions in binary form must reproduce the above copyright notice, this list
#    of conditions and the following disclaimer in the documentation and/or other
#    materials provided with the distribution.
#
# 3. Neither the name of the copyright holder nor the names of its contributors may be
#    used to endorse or promote products derived from this software without specific
#    prior written permission.
#
# THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
# EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
# MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
# THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
# SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
# PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
# INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
# STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
# THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

if(ARCH_ID MATCHES "x86-64" OR ARCH_ID MATCHES "amd64")
  set(RUST_ARCH "x86_64")
elseif(ARCH_ID MATCHES "(arm64|armv8a|armv8-a)")
  set(RUST_ARCH "aarch64")
elseif(ARCH_ID MATCHES "armv7-a")
  set(RUST_ARCH "armv7")
elseif(ARCH_ID MATCHES "i386")
  set(RUST_ARCH "i686")
elseif(ARCH_ID MATCHES "riscv64")
  set(RUST_ARCH "riscv64gc")
else()
  set(RUST_ARCH "${ARCH_ID}")
endif()

if(MINGW)
  set(RUST_PLATFORM "pc-windows")
  set(RUST_TOOLCHAIN "-gnu")
elseif(APPLE)
  if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    if(CMAKE_OSX_SYSROOT MATCHES "i[pP]hone[sS]imulator")
      set(RUST_PLATFORM "apple-ios-sim")
    else()
      set(RUST_PLATFORM "apple-ios")
    endif()
  else()
    set(RUST_PLATFORM "apple-darwin")
  endif()
  set(RUST_TOOLCHAIN "")
elseif(FREEBSD)
  set(RUST_PLATFORM "unknown-freebsd")
  set(RUST_TOOLCHAIN "")
elseif(OPENBSD)
  set(RUST_PLATFORM "unknown-openbsd")
  set(RUST_TOOLCHAIN "")
elseif(ANDROID)
  set(RUST_PLATFORM "linux-android")
  if(RUST_ARCH MATCHES "(arm|armv7)")
    set(RUST_TOOLCHAIN "eabi")
  else()
    set(RUST_TOOLCHAIN "")
  endif()
elseif(DRAGONFLY)
  set(RUST_PLATFORM "unknown-dragonfly")
  set(RUST_TOOLCHAIN "")
elseif(CMAKE_SYSTEM_NAME MATCHES "(SunOS|Solaris)")
  if(RUST_ARCH MATCHES "x86_64")
    set(RUST_PLATFORM "pc-solaris")
    set(RUST_TOOLCHAIN "")
  elseif(RUST_ARCH MATCHES "sparcv9")
    set(RUST_PLATFORM "sun-solaris")
    set(RUST_TOOLCHAIN "")
  endif()
else()
  set(RUST_PLATFORM "unknown-linux")

  if(CMAKE_CXX_COMPILER_TARGET AND CMAKE_C_COMPILER_TARGET AND NOT CMAKE_CXX_COMPILER_TARGET STREQUAL CMAKE_C_COMPILER_TARGET)
    message(FATAL_ERROR "CMAKE_C_COMPILER_TARGET and CMAKE_CXX_COMPILER_TARGET must match")
  endif()
  if(CMAKE_CXX_COMPILER_TARGET MATCHES "musl" OR CMAKE_C_COMPILER_TARGET MATCHES "musl")
    set(RUST_TOOLCHAIN "-musl")
  elseif(RUST_ARCH MATCHES "armv7")
    # Rust does support non-HF, yet Monero assumes HF for armv7
    set(RUST_TOOLCHAIN "-gnueabihf")
  else()
    set(RUST_TOOLCHAIN "-gnu")
  endif()
endif()

if(NOT CMAKE_CROSSCOMPILING AND NOT RUST_TARGET AND NOT CMAKE_CXX_COMPILER_TARGET AND NOT CMAKE_C_COMPILER_TARGET)
  execute_process(
    COMMAND rustc -vV
    RESULT_VARIABLE _RUSTC_RES
    OUTPUT_VARIABLE _RUSTC_VV
    ERROR_QUIET
  )
  if(_RUSTC_RES EQUAL 0 AND _RUSTC_VV MATCHES "host: (${RUST_ARCH}-[^\r\n]+)")
    set(_RUSTC_HOST "${CMAKE_MATCH_1}")
    if(NOT ("${RUST_PLATFORM}" STREQUAL "unknown-linux" AND RUST_ARCH MATCHES "armv7" AND NOT _RUSTC_HOST MATCHES "eabihf$"))
      set(RUST_TARGET "${_RUSTC_HOST}")
    endif()
  endif()
endif()
if(NOT RUST_TARGET)
  set(RUST_TARGET "${RUST_ARCH}-${RUST_PLATFORM}${RUST_TOOLCHAIN}")
endif()
message(STATUS "Using Rust target ${RUST_TARGET}")

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  if(SANITIZE)
    message(STATUS "Using Rust ASAN")
    # Rust ASAN is an experimental feature included in nightly at time of writing
    set(CARGO_CMD RUSTFLAGS=-Zsanitizer=address cargo +nightly build --locked --target "${RUST_TARGET}" ${CARGO_OPTIONS})
  else()
    set(CARGO_CMD cargo build --locked --target "${RUST_TARGET}" ${CARGO_OPTIONS})
  endif()
  set(TARGET_DIR "debug")
else ()
  set(CARGO_CMD cargo build --locked --target "${RUST_TARGET}" --release ${CARGO_OPTIONS})
  set(TARGET_DIR "release")
endif ()

set(FCMP_PP_RUST_HEADER_DIR "${MONERO_GENERATED_HEADERS_DIR}/fcmp_pp_rust")
set(FCMP_PP_RUST_HEADER "${FCMP_PP_RUST_HEADER_DIR}/fcmp++.h")
set(FCMP_PP_RUST_LIB "${CMAKE_CURRENT_BINARY_DIR}/libfcmp_pp_rust.a")

# Reconfiguration removes the copied outputs so changes to build options rerun Cargo.
file(REMOVE_RECURSE "${FCMP_PP_RUST_HEADER_DIR}")
file(MAKE_DIRECTORY "${FCMP_PP_RUST_HEADER_DIR}")

file(REMOVE "${FCMP_PP_RUST_LIB}")

if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.28")
  set(CARGO_JOB_SERVER_AWARE JOB_SERVER_AWARE TRUE)
endif()

if(CMAKE_HOST_UNIX)
  # Preserve GNU Make jobserver file descriptors, which cmake -E env closes.
  set(CARGO_ENV env)
else()
  set(CARGO_ENV ${CMAKE_COMMAND} -E env)
endif()

add_custom_command(
  COMMENT "Building fcmp++ rust lib"
  OUTPUT ${FCMP_PP_RUST_HEADER}
  OUTPUT ${FCMP_PP_RUST_LIB}
  DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/lib.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/Cargo.lock"
    "${CMAKE_CURRENT_SOURCE_DIR}/fcmp++.h"
  COMMAND ${CARGO_ENV} CARGO_TARGET_DIR=${CMAKE_CURRENT_BINARY_DIR} ${CARGO_CMD}
  COMMAND cp ${CMAKE_CURRENT_SOURCE_DIR}/fcmp++.h ${FCMP_PP_RUST_HEADER}
  COMMAND cp ${CMAKE_CURRENT_BINARY_DIR}/${RUST_TARGET}/${TARGET_DIR}/libfcmp_pp_rust.a ${FCMP_PP_RUST_LIB}
  COMMAND echo "Finished copying fcmp++ rust targets"
  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  ${CARGO_JOB_SERVER_AWARE}
  VERBATIM
)

add_custom_target(fcmp_pp_rust DEPENDS ${FCMP_PP_RUST_LIB})
