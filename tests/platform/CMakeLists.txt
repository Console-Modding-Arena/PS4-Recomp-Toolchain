cmake_minimum_required(VERSION 3.20)
project(ps4_platform_test C CXX)  # C: orbis_compat_verify compiles a C probe

# Linux host and PS4 (toolchain/ps4-cxx23.cmake). FreeBSD CI compiles main.cpp directly.
set(REXGLUE_DIR "" CACHE PATH "ReXGlue source with rexglue/patches applied (for rex/platform/freebsd_ucontext.h)")
if(NOT EXISTS "${REXGLUE_DIR}/include/rex/platform/freebsd_ucontext.h")
  message(FATAL_ERROR "REXGLUE_DIR must be a patched ReXGlue tree (got '${REXGLUE_DIR}')")
endif()

add_executable(platform main.cpp)
target_compile_features(platform PRIVATE cxx_std_23)
set_target_properties(platform PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(platform PRIVATE "${REXGLUE_DIR}/include")
find_package(Threads REQUIRED)
target_link_libraries(platform PRIVATE Threads::Threads)

if(PS4)
  if(NOT PS4_LIBCXX)
    message(FATAL_ERROR "configure with -DCMAKE_TOOLCHAIN_FILE=toolchain/ps4-cxx23.cmake")
  endif()
  target_link_libraries(platform PRIVATE SceLibcInternal)  # makecontext lives there, not in libc.a
  orbis_compat_verify()
  ps4_create_eboot(platform)
endif()
