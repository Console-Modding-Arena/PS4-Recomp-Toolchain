cmake_minimum_required(VERSION 3.20)
project(ps4_cxx23_test C CXX)  # C: orbis_compat_verify compiles a C probe

# Builds on a host (checks the test itself) and for the PS4 with toolchain/ps4-cxx23.cmake.
add_executable(cxx23 main.cpp)
target_compile_features(cxx23 PRIVATE cxx_std_23)
set_target_properties(cxx23 PROPERTIES CXX_EXTENSIONS OFF)

if(PS4)
  if(NOT PS4_LIBCXX)
    message(FATAL_ERROR "configure with -DCMAKE_TOOLCHAIN_FILE=toolchain/ps4-cxx23.cmake")
  endif()
  orbis_compat_verify()
  ps4_create_eboot(cxx23)
endif()
