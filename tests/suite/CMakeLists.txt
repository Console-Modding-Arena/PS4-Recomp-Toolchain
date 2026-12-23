cmake_minimum_required(VERSION 3.25)
project(ps4_hw_suite C CXX)  # C: orbis_compat_verify compiles a C probe

# The one hardware package: tests/cxx23, tests/platform and tests/runtime in one program (each
# test's main renamed), plus the suite runner. Linux host (CI) and PS4 (toolchain/ps4-cxx23.cmake).
set(REXGLUE_DIR "" CACHE PATH "ReXGlue source with rexglue/patches applied and core submodules")
if(NOT EXISTS "${REXGLUE_DIR}/include/rex/platform/freebsd_ucontext.h")
  message(FATAL_ERROR "REXGLUE_DIR must be a patched ReXGlue tree (got '${REXGLUE_DIR}')")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(REXGLUE_CORE_ONLY ON CACHE BOOL "" FORCE)
set(REXGLUE_ENABLE_TRACY OFF CACHE BOOL "" FORCE)
add_subdirectory("${REXGLUE_DIR}" rexglue-sdk)

set(_t "${CMAKE_CURRENT_SOURCE_DIR}/..")
add_executable(suite main.cpp "${_t}/cxx23/main.cpp" "${_t}/platform/main.cpp" "${_t}/runtime/main.cpp")
foreach(_n cxx23 platform runtime)
  set_source_files_properties("${_t}/${_n}/main.cpp" PROPERTIES COMPILE_DEFINITIONS "main=${_n}_main")
endforeach()
target_compile_definitions(suite PRIVATE HARNESS_SUITE)
find_package(Threads REQUIRED)
target_link_libraries(suite PRIVATE rex::core Threads::Threads)

if(PS4)
  if(NOT PS4_LIBCXX)
    message(FATAL_ERROR "configure with -DCMAKE_TOOLCHAIN_FILE=toolchain/ps4-cxx23.cmake")
  endif()
  target_link_libraries(suite PRIVATE SceLibcInternal)  # makecontext (fibers)
  orbis_compat_verify()
  ps4_create_eboot(suite)
endif()
