cmake_minimum_required(VERSION 3.20)
project(tonic LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LLVM REQUIRED CONFIG)
find_package(Clang REQUIRED CONFIG)
find_package(LLD REQUIRED CONFIG)

include_directories(${LLVM_INCLUDE_DIRS} ${CLANG_INCLUDE_DIRS} ${LLD_INCLUDE_DIRS})
add_definitions(${LLVM_DEFINITIONS})

add_executable(tonic
    src/main.cpp
    src/driver.cpp
    src/linkers.cpp
    src/target.cpp
    src/sysroot.cpp
    src/glibc_stubs.cpp
    src/mingw_implibs.cpp
    src/cc1_main.cpp
    src/cc1as_main.cpp
    src/ar_main.cpp)

if(NOT LLVM_ENABLE_RTTI)
    target_compile_options(tonic PRIVATE -fno-rtti)
endif()
if(NOT LLVM_ENABLE_EH)
    target_compile_options(tonic PRIVATE -fno-exceptions)
endif()
if(APPLE)
    # As in Zig build.zig:955, keep out-of-line Clang symbols available to plugins.
    target_compile_options(tonic PRIVATE -fvisibility-inlines-hidden)
endif()

llvm_map_components_to_libnames(LLVM_LIBRARIES all dlltooldriver libdriver windowsdriver)

target_link_libraries(tonic PRIVATE
    clangFrontendTool
    clangFrontend
    clangDriver
    clangCodeGen
    clangSerialization
    clangParse
    clangSema
    clangAnalysis
    clangEdit
    clangAST
    clangLex
    clangBasic
    clangSupport
    clangOptions
    clangAPINotes
    lldMinGW
    lldCOFF
    lldELF
    lldMachO
    lldWasm
    lldCommon
    ${LLVM_LIBRARIES})

install(TARGETS tonic RUNTIME DESTINATION .)

option(TONIC_BUILD_TOOLS "Build the sysroot update tools" OFF)
if(TONIC_BUILD_TOOLS)
    add_subdirectory(tools)
endif()
