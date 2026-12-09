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
if(Python3_FOUND AND NOT WIN32)
  add_test(NAME codegen_semantics
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_codegen.py $<TARGET_FILE:cafe-recomp> ${CMAKE_SOURCE_DIR}/runtime/include)
endif()
