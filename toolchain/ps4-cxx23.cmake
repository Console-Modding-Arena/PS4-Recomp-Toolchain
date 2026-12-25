# SPDX-License-Identifier: MIT
# CMake toolchain file for C++23 on the PS4: the orbis-porting-kit toolchain with the SDK's
# libc++ 11 replaced by the libc++ 22 from scripts/build-libcxx.sh.
#
#   cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE=<this repo>/toolchain/ps4-cxx23.cmake \
#         -DORBIS_KIT_DIR=<orbis-porting-kit> -DPS4_LIBCXX=<build-libcxx.sh prefix> ...
#
# Differences from the kit's toolchain file:
#   - C++ headers come from PS4_LIBCXX; -nostdinc++ keeps the SDK's libc++ 11 headers out
#   - our header fixes (orbis-fixinc) sit right after libc++ for C++ and first for C
#   - __FreeBSD__ undefined, -march=btver2, as libc++ was built
#   - -nostdlibinc: no fallback to the build machine's /usr/include (-isysroot is Darwin-only)
#   - links libc++.a (libc++abi inside) + the SDK's libunwind instead of -lc++

foreach(_v ORBIS_KIT_DIR PS4_LIBCXX)
  if(NOT ${_v} AND DEFINED ENV{${_v}})
    set(${_v} "$ENV{${_v}}")
  endif()
  if(NOT ${_v})
    message(FATAL_ERROR "${_v} is not set: pass -D${_v}=... or set it in the environment")
  endif()
endforeach()
set(ORBIS_KIT_DIR "${ORBIS_KIT_DIR}" CACHE PATH "orbis-porting-kit checkout")
set(PS4_LIBCXX "${PS4_LIBCXX}" CACHE PATH "Install prefix of scripts/build-libcxx.sh")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ORBIS_KIT_DIR PS4_LIBCXX)

include("${ORBIS_KIT_DIR}/cmake/ps4-openorbis.cmake")

set(_fixinc "${PS4_LIBCXX}/include/orbis-fixinc")
foreach(_f "${PS4_LIBCXX}/lib/libc++.a" "${PS4_LIBCXX}/include/c++/v1/print" "${_fixinc}/math.h")
  if(NOT EXISTS "${_f}")
    message(FATAL_ERROR "${_f} is missing: run scripts/build-libcxx.sh <llvm src> ${PS4_LIBCXX}")
  endif()
endforeach()

# CMake reads a toolchain file more than once and the kit's file is guarded, so the flags may
# already be ours: only swap once.
string(FIND "${CMAKE_CXX_FLAGS_INIT}" "-nostdinc++ -isystem ${PS4_LIBCXX}/include/c++/v1" _done)
if(_done EQUAL -1)
  # REPLACE is silent when nothing matches, so check it matched: a kit change that renamed these
  # flags would otherwise build against libc++ 11 without a word.
  set(_old_cxx "-isystem ${OO_PS4_TOOLCHAIN}/include/c++/v1")
  string(FIND "${CMAKE_CXX_FLAGS_INIT}" "${_old_cxx}" _at)
  if(_at EQUAL -1)
    message(FATAL_ERROR "ps4-cxx23: the kit's C++ flags no longer contain '${_old_cxx}'; update this file")
  endif()
  string(REPLACE "${_old_cxx}" "-nostdinc++ -isystem ${PS4_LIBCXX}/include/c++/v1 -isystem ${_fixinc}"
         CMAKE_CXX_FLAGS_INIT "${CMAKE_CXX_FLAGS_INIT}")
  set(CMAKE_C_FLAGS_INIT "-isystem ${_fixinc} ${CMAKE_C_FLAGS_INIT}")
  set(CMAKE_ASM_FLAGS_INIT "-isystem ${_fixinc} ${CMAKE_ASM_FLAGS_INIT}")
  foreach(_lang C CXX ASM)
    set(CMAKE_${_lang}_FLAGS_INIT "${CMAKE_${_lang}_FLAGS_INIT} -march=btver2 -U__FreeBSD__ -nostdlibinc")
  endforeach()
endif()

# .bss gets file bytes (ps4-data-in-file.ld says why). After the kit's include, which sets this.
string(APPEND CMAKE_EXE_LINKER_FLAGS_INIT " -Wl,--script=${CMAKE_CURRENT_LIST_DIR}/ps4-data-in-file.ld")

set(CMAKE_C_STANDARD_LIBRARIES
    "-lc -lkernel ${PS4_LIBCXX}/lib/libc++.a ${OO_PS4_TOOLCHAIN}/lib/libunwind.a ${ORBIS_CRT1}")
set(CMAKE_CXX_STANDARD_LIBRARIES "${CMAKE_C_STANDARD_LIBRARIES}")
