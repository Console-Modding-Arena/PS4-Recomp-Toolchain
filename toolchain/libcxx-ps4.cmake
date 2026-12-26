# SPDX-License-Identifier: MIT
# libc++ configuration from skate3-ps4 (OnlyMoisties), toolchain/libcxx-ps4.cmake; see CREDITS.md.
# CMake cache script: libc++ + libc++abi (LLVM 22) as static libraries for the PS4, against the
# OpenOrbis SDK's musl libc and the orbis-compat header overlay. The SDK's own libc++ is version 11,
# too old for the C++23 the ReXGlue runtime is written in.
#
# Driven by scripts/build-libcxx.sh, which passes PS4_FIXINC and the install prefix. Needs
# OO_PS4_TOOLCHAIN and ORBIS_COMPAT_DIR in the environment (the setup-orbis action exports both).

foreach(_v OO_PS4_TOOLCHAIN ORBIS_COMPAT_DIR)
  if(NOT DEFINED ENV{${_v}})
    message(FATAL_ERROR "${_v} is not set (run the orbis-porting-kit setup-orbis action first)")
  endif()
endforeach()
if(NOT PS4_FIXINC)
  message(FATAL_ERROR "PS4_FIXINC is not set (use scripts/build-libcxx.sh)")
endif()
set(_sdk "$ENV{OO_PS4_TOOLCHAIN}")
set(_compat "$ENV{ORBIS_COMPAT_DIR}")

# FreeBSD, not Generic: Generic makes the unused shared targets collide with the static ones.
set(CMAKE_SYSTEM_NAME FreeBSD CACHE STRING "")
set(CMAKE_SYSTEM_PROCESSOR x86_64 CACHE STRING "")
set(CMAKE_C_COMPILER clang CACHE STRING "")
set(CMAKE_CXX_COMPILER clang++ CACHE STRING "")
set(CMAKE_AR llvm-ar CACHE STRING "")
set(CMAKE_RANLIB llvm-ranlib CACHE STRING "")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY CACHE STRING "")
# Without a link step, check_library_exists reports every function as present. Answer the ones that
# change code: the SDK's C library has no __cxa_thread_atexit_impl (a false "yes" made
# __cxa_thread_atexit call it, an undefined symbol at link time).
set(LIBCXXABI_HAS_CXA_THREAD_ATEXIT_IMPL OFF CACHE BOOL "")
set(CMAKE_BUILD_TYPE Release CACHE STRING "")

# Same target and platform macros as the orbis-porting-kit toolchain file, plus -march for the
# Jaguar CPU. __FreeBSD__ is undefined: the triple is FreeBSD's but the C library is musl.
# Include order: our fixes, then orbis-compat's, then the SDK's headers. -nostdlibinc drops the
# host's /usr/include: -isysroot only applies to Darwin targets, so without it clang falls back to
# the build machine's Linux headers for anything the SDK lacks (seen: linux/random.h).
set(_flags "--target=x86_64-pc-freebsd12-elf -march=btver2 -fPIC -funwind-tables -D__PS4__ -DPS4 -DORBIS -D__ORBIS__ -D_BSD_SOURCE=1 -U__FreeBSD__ -nostdlibinc -isysroot ${_sdk} -isystem ${PS4_FIXINC} -isystem ${_compat}/include -isystem ${_sdk}/include")
set(CMAKE_C_FLAGS "${_flags}" CACHE STRING "")
set(CMAKE_CXX_FLAGS "${_flags} -nostdinc++" CACHE STRING "")
set(CMAKE_ASM_FLAGS "${_flags}" CACHE STRING "")

set(LLVM_ENABLE_RUNTIMES "libcxx;libcxxabi" CACHE STRING "")
set(LIBCXX_ENABLE_SHARED OFF CACHE BOOL "")
set(LIBCXX_ENABLE_STATIC ON CACHE BOOL "")
set(LIBCXXABI_ENABLE_SHARED OFF CACHE BOOL "")
set(LIBCXXABI_ENABLE_STATIC ON CACHE BOOL "")
set(LIBCXX_ENABLE_STATIC_ABI_LIBRARY ON CACHE BOOL "")  # libc++abi merged into libc++.a
set(LIBCXX_CXX_ABI libcxxabi CACHE STRING "")
set(LIBCXX_HAS_MUSL_LIBC ON CACHE BOOL "")
set(LIBCXX_HAS_PTHREAD_API ON CACHE BOOL "")
set(LIBCXXABI_HAS_PTHREAD_API ON CACHE BOOL "")
set(LIBCXXABI_ENABLE_THREADS ON CACHE BOOL "")
set(LIBCXXABI_USE_LLVM_UNWINDER OFF CACHE BOOL "")  # link the SDK's libunwind instead
set(LIBCXX_USE_COMPILER_RT OFF CACHE BOOL "")
set(LIBCXXABI_USE_COMPILER_RT OFF CACHE BOOL "")
set(LIBCXX_ENABLE_ABI_LINKER_SCRIPT OFF CACHE BOOL "")
set(LIBCXX_ENABLE_TIME_ZONE_DATABASE OFF CACHE BOOL "")
set(LIBCXX_ENABLE_FILESYSTEM ON CACHE BOOL "")
set(LIBCXX_ENABLE_LOCALIZATION ON CACHE BOOL "")
set(LIBCXX_ENABLE_WIDE_CHARACTERS ON CACHE BOOL "")
set(LIBCXX_HARDENING_MODE none CACHE STRING "")
set(LIBCXX_INSTALL_MODULES OFF CACHE BOOL "")
set(LIBCXX_INCLUDE_TESTS OFF CACHE BOOL "")
set(LIBCXX_INCLUDE_BENCHMARKS OFF CACHE BOOL "")
set(LIBCXX_INCLUDE_DOCS OFF CACHE BOOL "")
set(LIBCXXABI_INCLUDE_TESTS OFF CACHE BOOL "")
set(LLVM_INCLUDE_TESTS OFF CACHE BOOL "")
