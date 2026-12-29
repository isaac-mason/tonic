cmake_minimum_required(VERSION 3.20)
project(tonic_tools LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

foreach(tool gen_stubs process_headers update_glibc update_mingw update_bsd update_linux_headers fetch_macos_headers gen_macos_headers_source cut_ios_stub)
    add_executable(${tool} ${CMAKE_CURRENT_SOURCE_DIR}/${tool}.cpp)
endforeach()

add_executable(update_glibc_symbols update_glibc_symbols.cpp ../src/glibc_symbols.cpp)

add_executable(extract_pkg extract_pkg.cpp vendor/puff/puff.c vendor/xz/standalone.c)
target_include_directories(extract_pkg PRIVATE vendor/xz)
