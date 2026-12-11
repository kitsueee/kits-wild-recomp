cmake_minimum_required(VERSION 3.20)
project(botw_recomp CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# zlib: use the system copy if present (Linux), otherwise fetch it (Windows/MSVC)
find_package(ZLIB QUIET)
if(NOT ZLIB_FOUND)
  include(FetchContent)
  FetchContent_Declare(zlib
    GIT_REPOSITORY https://github.com/madler/zlib.git
    GIT_TAG v1.3.1)
  set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(zlib)
  add_library(ZLIB::ZLIB ALIAS zlibstatic)
  target_include_directories(zlibstatic PUBLIC ${zlib_SOURCE_DIR} ${zlib_BINARY_DIR})
endif()

add_library(rpxload STATIC loader/src/rpx.cpp)
target_include_directories(rpxload PUBLIC loader/include)
target_link_libraries(rpxload PUBLIC ZLIB::ZLIB)

add_executable(rpxinfo tools/rpxinfo/main.cpp)
target_link_libraries(rpxinfo PRIVATE rpxload)

enable_testing()
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME rpx_synthetic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_rpx.py $<TARGET_FILE:rpxinfo>)
endif()

add_library(cafe_analyse STATIC recompiler/src/analyse.cpp)
target_include_directories(cafe_analyse PUBLIC recompiler/include)
target_link_libraries(cafe_analyse PUBLIC rpxload)

add_executable(cafe-analyse recompiler/src/analyse_main.cpp)
target_link_libraries(cafe-analyse PRIVATE cafe_analyse)

add_executable(cafe-recomp recompiler/src/codegen.cpp recompiler/src/recomp_main.cpp)
target_link_libraries(cafe-recomp PRIVATE cafe_analyse)
# lfs/stfs bit preservation (signaling NaNs), all platforms
add_executable(float_bits tests/float_bits.cpp)
target_include_directories(float_bits PRIVATE runtime/include)
add_test(NAME float_bits COMMAND float_bits)
if(Python3_FOUND AND NOT WIN32)
  add_test(NAME codegen_semantics
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_codegen.py $<TARGET_FILE:cafe-recomp> ${CMAKE_SOURCE_DIR}/runtime/include)
endif()

# ---- runtime ----
add_library(cafe_runtime OBJECT
  runtime/src/core.cpp
  runtime/src/loader.cpp
  runtime/src/main.cpp
  runtime/src/hle_coreinit_basic.cpp
  runtime/src/hle_coreinit_fs.cpp
  runtime/src/hle_coreinit_mem.cpp
  runtime/src/hle_coreinit_thread.cpp
  runtime/src/hle_gx2.cpp
  runtime/src/hle_misc.cpp
  runtime/src/window.cpp
  runtime/src/gpu_capture.cpp
  runtime/src/settings.cpp
  runtime/src/game_paths.cpp
  runtime/src/controls.cpp
  runtime/src/menu_probe.cpp
  runtime/src/menu_click.cpp
  runtime/src/h264_glue.cpp
  runtime/src/settings_ui.cpp
  runtime/src/mods.cpp
  runtime/src/graphic_packs.cpp
  runtime/src/audio_out.cpp
  runtime/src/audio_glue.cpp
  runtime/src/hooks.cpp
  runtime/src/cemu_glue.cpp)
target_include_directories(cafe_runtime PUBLIC runtime/include third_party/cemu)
set_target_properties(cafe_runtime PROPERTIES CXX_STANDARD 20)

# Code taken from Cemu (MPL-2.0, see third_party/cemu/LICENSE.txt)
file(GLOB CEMU_SOURCES CONFIGURE_DEPENDS
  third_party/cemu/Cafe/HW/Latte/LatteAddrLib/*.cpp
  third_party/cemu/Cafe/OS/libs/gx2/*.cpp
  third_party/cemu/Cafe/OS/libs/snd_core/*.cpp
  third_party/cemu/Cafe/OS/libs/h264_avc/*.cpp
  third_party/cemu/Cafe/OS/libs/h264_avc/parser/*.cpp
  third_party/cemu/Common/CafeStaticVar.cpp)
target_sources(cafe_runtime PRIVATE ${CEMU_SOURCES})
# H.264 decoder for movies: Android's libavc (Apache-2.0, see third_party/cemu/dependencies/ih264d/NOTICE), as used by Cemu
add_subdirectory(third_party/cemu/dependencies/ih264d EXCLUDE_FROM_ALL)
set_property(TARGET ih264d PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")   # match the rest of the build
set_property(TARGET ih264d PROPERTY POSITION_INDEPENDENT_CODE ON)
# its x86 fast paths use SSSE3/SSE4.1/SSE4.2 intrinsics; Clang and GCC (incl. clang-cl) need the target features enabled
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64" AND CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(ih264d PRIVATE -msse4.2)
endif()
target_link_libraries(cafe_runtime PUBLIC ih264d)

target_link_libraries(cafe_runtime PUBLIC rpxload)
find_package(Threads REQUIRED)
target_link_libraries(cafe_runtime PUBLIC Threads::Threads)

# ---- renderer dependencies: an installed copy if found, otherwise the version Cemu uses ----
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)
FetchContent_Declare(fmt GIT_REPOSITORY https://github.com/fmtlib/fmt.git GIT_TAG 12.1.0 GIT_SHALLOW TRUE)
FetchContent_Declare(vulkan_headers GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git GIT_TAG 01393c3df0e5285b54ee6527466513f9e614be94)
FetchContent_Declare(imgui GIT_REPOSITORY https://github.com/ocornut/imgui.git GIT_TAG f65bcf481ab34cd07d3909aab1479f409fa79f2f)
FetchContent_Declare(glm GIT_REPOSITORY https://github.com/g-truc/glm.git GIT_TAG 1.0.1 GIT_SHALLOW TRUE)
FetchContent_Declare(glslang GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git GIT_TAG 15.1.0 GIT_SHALLOW TRUE)
FetchContent_Declare(zstd URL https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz SOURCE_SUBDIR build/cmake)
FetchContent_Declare(boost URL https://github.com/boostorg/boost/releases/download/boost-1.86.0/boost-1.86.0-cmake.tar.xz)

set(FMT_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(fmt)
FetchContent_GetProperties(vulkan_headers)
FetchContent_MakeAvailable(vulkan_headers)
FetchContent_MakeAvailable(imgui)
find_package(glm CONFIG QUIET)
if(NOT glm_FOUND)
  FetchContent_MakeAvailable(glm)
endif()
find_package(glslang CONFIG QUIET)
if(NOT glslang_FOUND)
  set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
  set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
  set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(glslang)
endif()
find_package(zstd CONFIG QUIET)
if(NOT zstd_FOUND)
  set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
  set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(zstd)
  add_library(zstd::libzstd_static ALIAS libzstd_static)
  target_include_directories(libzstd_static INTERFACE $<BUILD_INTERFACE:${zstd_SOURCE_DIR}/lib>)
endif()
find_package(glfw3 3.3 QUIET)
if(NOT glfw3_FOUND)
  FetchContent_Declare(glfw GIT_REPOSITORY https://github.com/glfw/glfw.git GIT_TAG 3.4 GIT_SHALLOW TRUE)
  set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(glfw)
endif()
find_package(Boost 1.80 QUIET)
if(NOT Boost_FOUND)
  set(BOOST_INCLUDE_LIBRARIES container nowide algorithm predef optional static_string random)
  FetchContent_MakeAvailable(boost)
endif()

add_library(imgui_core STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp)
target_include_directories(imgui_core PUBLIC ${imgui_SOURCE_DIR})

# Cemu's renderer (MPL-2.0): GPU core, shader decompiler, Vulkan backend
file(GLOB_RECURSE CEMU_RENDERER_SOURCES CONFIGURE_DEPENDS
  third_party/cemu/Cafe/HW/Latte/Core/*.cpp
  third_party/cemu/Cafe/HW/Latte/Common/*.cpp
  third_party/cemu/Cafe/HW/Latte/LegacyShaderDecompiler/*.cpp
  third_party/cemu/Cafe/HW/Latte/ShaderInfo/*.cpp
  third_party/cemu/Cafe/HW/Latte/Transcompiler/*.cpp
  third_party/cemu/Cafe/HW/Latte/Renderer/*.cpp
  third_party/cemu/Cafe/HW/Latte/Renderer/Vulkan/*.cpp
  third_party/cemu/Cafe/OS/libs/TCL/*.cpp
  third_party/cemu/util/*.cpp
  third_party/cemu/imgui/*.cpp
  third_party/cemu/openssl/*.cpp
  third_party/cemu/Cemu/FileCache/*.cpp
  third_party/cemu/Common/cpu_features.cpp)
list(FILTER CEMU_RENDERER_SOURCES EXCLUDE REGEX "Mac\\.cpp$|Metal|OpenGL")
if(WIN32)
  list(FILTER CEMU_RENDERER_SOURCES EXCLUDE REGEX "Linux\\.cpp$|Unix\\.cpp$|_unix\\.cpp$")
  list(APPEND CEMU_RENDERER_SOURCES third_party/cemu/Common/windows/FileStream_win32.cpp third_party/cemu/Common/windows/platform.cpp)
else()
  list(FILTER CEMU_RENDERER_SOURCES EXCLUDE REGEX "Win\\.cpp$|_win32\\.cpp$")
  list(APPEND CEMU_RENDERER_SOURCES third_party/cemu/Common/unix/FileStream_unix.cpp third_party/cemu/Common/unix/platform.cpp)
endif()
target_sources(cafe_runtime PRIVATE ${CEMU_RENDERER_SOURCES})
set(CEMU_ALL_SOURCES ${CEMU_SOURCES} ${CEMU_RENDERER_SOURCES})
target_include_directories(cafe_runtime PUBLIC third_party/cemu/gui/interface third_party/cemu/Cafe)
target_compile_definitions(cafe_runtime PUBLIC ENABLE_VULKAN VK_NO_PROTOTYPES FMT_HEADER_ONLY
  EMULATOR_VERSION_MAJOR=0 EMULATOR_VERSION_MINOR=0 EMULATOR_VERSION_PATCH=0)
if(WIN32)
  target_compile_definitions(cafe_runtime PUBLIC VK_USE_PLATFORM_WIN32_KHR WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(cafe_runtime PUBLIC ole32 shell32)   # folder picker (game_paths.cpp)
else()
  target_compile_definitions(cafe_runtime PUBLIC VK_USE_PLATFORM_XLIB_KHR VK_USE_PLATFORM_XCB_KHR)
endif()
target_link_libraries(cafe_runtime PUBLIC fmt::fmt-header-only Vulkan::Headers imgui_core glm::glm zstd::libzstd_static glfw)
if(TARGET glslang::glslang)
  target_link_libraries(cafe_runtime PUBLIC glslang::glslang glslang::SPIRV)
else()
  target_link_libraries(cafe_runtime PUBLIC glslang SPIRV)
endif()
if(glslang_SOURCE_DIR)
  # A fetched glslang keeps SPIRV/ at the top of its source tree; Cemu includes the installed
  # layout (<glslang/SPIRV/...>), so forward that header and expose the source tree.
  file(WRITE ${CMAKE_BINARY_DIR}/glslang_fwd/glslang/SPIRV/GlslangToSpv.h
    "#pragma once\n#include \"${glslang_SOURCE_DIR}/SPIRV/GlslangToSpv.h\"\n")
  target_include_directories(cafe_runtime PRIVATE ${CMAKE_BINARY_DIR}/glslang_fwd ${glslang_SOURCE_DIR})
endif()
if(Boost_FOUND)
  target_include_directories(cafe_runtime PUBLIC ${Boost_INCLUDE_DIRS})
else()
  target_link_libraries(cafe_runtime PUBLIC Boost::container Boost::nowide Boost::algorithm Boost::predef Boost::random)
endif()

# ---- code patches (Cemu graphic pack format), applied by the recompiler: Cemu's PPC assembler + our reader
add_library(cafe_patches STATIC recompiler/src/patches.cpp recompiler/src/patch_log.cpp third_party/cemu/Cemu/PPCAssembler/ppcAssembler.cpp)
target_include_directories(cafe_patches PUBLIC recompiler/include third_party/cemu runtime/include)
target_compile_definitions(cafe_patches PUBLIC FMT_HEADER_ONLY)
set_target_properties(cafe_patches PROPERTIES CXX_STANDARD 20)   # Cemu code needs C++20
target_link_libraries(cafe_patches PUBLIC fmt::fmt-header-only glm::glm)   # precompiled.h includes glm
if(Boost_FOUND)
  target_include_directories(cafe_patches PUBLIC ${Boost_INCLUDE_DIRS})
else()
  target_link_libraries(cafe_patches PUBLIC Boost::container Boost::nowide Boost::algorithm Boost::predef Boost::static_string)
endif()
if(WIN32)
  target_compile_definitions(cafe_patches PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX)
endif()
if(MSVC)
  set_source_files_properties(third_party/cemu/Cemu/PPCAssembler/ppcAssembler.cpp PROPERTIES COMPILE_OPTIONS "-Wno-everything")
else()
  set_source_files_properties(third_party/cemu/Cemu/PPCAssembler/ppcAssembler.cpp PROPERTIES COMPILE_OPTIONS "-w")
endif()
target_link_libraries(cafe-recomp PRIVATE cafe_patches)
add_executable(cafe-patchcheck recompiler/src/patchcheck_main.cpp)
target_link_libraries(cafe-patchcheck PRIVATE cafe_patches cafe_analyse)

if(MSVC)
  set_source_files_properties(${CEMU_ALL_SOURCES} PROPERTIES COMPILE_OPTIONS "/FICommon/precompiled.h;-Wno-everything")
else()
  set_source_files_properties(${CEMU_ALL_SOURCES} PROPERTIES COMPILE_OPTIONS "-include;Common/precompiled.h;-w")
endif()

# ---- the game: only when PPC_DIR points at code generated by cafe-recomp from YOUR game files ----
set(PPC_DIR "" CACHE PATH "Folder with generated ppc_*.cpp files (never commit these)")
if(PPC_DIR)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "Generated code needs Clang (on Windows: configure with -T ClangCL)")
  endif()
  file(GLOB PPC_SOURCES CONFIGURE_DEPENDS "${PPC_DIR}/ppc_*.cpp")
  add_executable(botw ${PPC_SOURCES})
  target_include_directories(botw PRIVATE ${PPC_DIR})
  target_link_libraries(botw PRIVATE cafe_runtime)
  # main() lives in the runtime library; make sure the linker keeps it
  if(MSVC)
    target_compile_options(botw PRIVATE /clang:-O2 /clang:-fno-strict-aliasing -Wno-unused-label -Wno-unused-variable)
    target_link_options(botw PRIVATE /STACK:16777216)
  else()
    target_compile_options(botw PRIVATE -O2 -fno-strict-aliasing -Wno-unused-label -Wno-unused-variable)
    target_link_options(botw PRIVATE -rdynamic)
  endif()
endif()

add_executable(runtime-linkcheck EXCLUDE_FROM_ALL tests/linkcheck/linkcheck.cpp)
target_link_libraries(runtime-linkcheck PRIVATE cafe_runtime)
