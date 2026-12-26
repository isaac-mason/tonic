get_filename_component(tonic "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
include_directories("${tonic}/src" "${LLVM_MAIN_SRC_DIR}/../third-party/siphash/include")
add_definitions(-DTONIC_CACHE_TEST_BUILD=1)

set(LLVM_LINK_COMPONENTS Support)
add_llvm_executable(cache-test "${tonic}/tests/cache.cpp" "${tonic}/src/cache.cpp")

set(LLVM_LINK_COMPONENTS Object Support)
add_llvm_executable(piece-runner
    "${tonic}/tests/piece-runner.cpp"
    "${tonic}/src/cache.cpp"
    "${tonic}/src/pieces.cpp"
    "${tonic}/src/runtime_exports.cpp"
    "${tonic}/src/strong_symbols.cpp")
