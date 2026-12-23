cmake_minimum_required(VERSION 3.25)
project(ps4_runtime_test C CXX)

# ReXGlue core's runtime on the target. Linux host (CI) and PS4 (toolchain/ps4-cxx23.cmake).
set(REXGLUE_DIR "" CACHE PATH "ReXGlue source with rexglue/patches applied and core submodules")
if(NOT EXISTS "${REXGLUE_DIR}/include/rex/platform/freebsd_ucontext.h")
  message(FATAL_ERROR "REXGLUE_DIR must be a patched ReXGlue tree (got '${REXGLUE_DIR}')")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(REXGLUE_CORE_ONLY ON CACHE BOOL "" FORCE)
set(REXGLUE_ENABLE_TRACY OFF CACHE BOOL "" FORCE)
add_subdirectory("${REXGLUE_DIR}" rexglue-sdk)

add_executable(runtime main.cpp)
target_link_libraries(runtime PRIVATE rex::core)

if(PS4)
  target_link_libraries(runtime PRIVATE SceLibcInternal)  # makecontext (fibers)
  orbis_compat_verify()
  ps4_create_eboot(runtime)
endif()
