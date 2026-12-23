cmake_minimum_required(VERSION 3.25)
project(headless_ui_test C CXX)

# All of ReXGlue (patched, headless UI) plus the headless UI loop test. Linux host only: the loop
# has no PS4-specific code, and the PS4 build of the same sources is checked by CI's full-ps4 job.
set(REXGLUE_DIR "" CACHE PATH "ReXGlue source with rexglue/patches applied and the full submodules")
if(NOT EXISTS "${REXGLUE_DIR}/include/rex/ui/windowed_app_context_headless.h")
  message(FATAL_ERROR "REXGLUE_DIR must be a ReXGlue tree with patch 0002 (got '${REXGLUE_DIR}')")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(REXGLUE_HEADLESS_UI ON CACHE BOOL "" FORCE)
set(REXGLUE_ENABLE_TRACY OFF CACHE BOOL "" FORCE)
add_subdirectory("${REXGLUE_DIR}" rexglue-sdk)

add_executable(headless_ui main.cpp)
target_link_libraries(headless_ui PRIVATE rex::runtime)

# The sources rexglue_configure_target compiles into every app, built here too: they see the
# headless define only through rex::runtime, which nothing else in this tree checks.
add_library(headless_app_sources OBJECT
  "${REXGLUE_DIR}/src/ui/rex_app.cpp"
  "${REXGLUE_DIR}/src/ui/windowed_app_main_sdl.cpp")
# imgui as apps add it themselves (WWE: its thirdparty/imgui include).
target_link_libraries(headless_app_sources PRIVATE rex::runtime imgui)
add_dependencies(headless_ui headless_app_sources)
