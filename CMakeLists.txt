cmake_minimum_required(VERSION 3.20)
project(tonic LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LLVM REQUIRED CONFIG)
find_package(Clang REQUIRED CONFIG)
find_package(LLD REQUIRED CONFIG)

include_directories(${LLVM_INCLUDE_DIRS} ${CLANG_INCLUDE_DIRS} ${LLD_INCLUDE_DIRS} ${CMAKE_CURRENT_BINARY_DIR})
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/src)
add_definitions(${LLVM_DEFINITIONS})

include(TableGen)
if(LLVM_TABLEGEN)
    set(LLVM_TABLEGEN_EXE "${LLVM_TABLEGEN}")
    set(LLVM_TABLEGEN_TARGET "${LLVM_TABLEGEN}")
else()
    set(LLVM_TABLEGEN_EXE llvm-tblgen)
    set(LLVM_TABLEGEN_TARGET llvm-tblgen)
endif()
set(LLVM_OBJCOPY_DIR ${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/llvm/tools/llvm-objcopy)

set(LLVM_TARGET_DEFINITIONS ${LLVM_OBJCOPY_DIR}/ObjcopyOpts.td)
tablegen(LLVM ObjcopyOpts.inc -gen-opt-parser-defs EXTRA_INCLUDES ${LLVM_OBJCOPY_DIR})

set(LLVM_TARGET_DEFINITIONS ${LLVM_OBJCOPY_DIR}/InstallNameToolOpts.td)
tablegen(LLVM InstallNameToolOpts.inc -gen-opt-parser-defs EXTRA_INCLUDES ${LLVM_OBJCOPY_DIR})

set(LLVM_TARGET_DEFINITIONS ${LLVM_OBJCOPY_DIR}/BitcodeStripOpts.td)
tablegen(LLVM BitcodeStripOpts.inc -gen-opt-parser-defs EXTRA_INCLUDES ${LLVM_OBJCOPY_DIR})

set(LLVM_TARGET_DEFINITIONS ${LLVM_OBJCOPY_DIR}/StripOpts.td)
tablegen(LLVM StripOpts.inc -gen-opt-parser-defs EXTRA_INCLUDES ${LLVM_OBJCOPY_DIR})

set(LLVM_TARGET_DEFINITIONS ${LLVM_OBJCOPY_DIR}/ExtractBundleEntryOpts.td)
tablegen(LLVM ExtractBundleEntryOpts.inc -gen-opt-parser-defs EXTRA_INCLUDES ${LLVM_OBJCOPY_DIR})

set(LLVM_DSYMUTIL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/llvm/tools/dsymutil)
set(LLVM_TARGET_DEFINITIONS ${LLVM_DSYMUTIL_DIR}/Options.td)
tablegen(LLVM Options.inc -gen-opt-parser-defs EXTRA_INCLUDES ${LLVM_DSYMUTIL_DIR})

set(LLD_MACHO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/lld/MachO)
set(LLD_VERSION "${LLVM_PACKAGE_VERSION}")
configure_file(llvm-project/lld/include/lld/Common/Version.inc.in macho/lld/Common/Version.inc @ONLY)
set(LLVM_TARGET_DEFINITIONS ${LLD_MACHO_DIR}/Options.td)
tablegen(LLVM macho/Options.inc -gen-opt-parser-defs EXTRA_INCLUDES ${LLD_MACHO_DIR})
set_source_files_properties(src/ios_inputs.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/macho;${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/lld;${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/libunwind/include")

set(CLANG_DRIVER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/clang/tools/driver)
set(CLANG_SCAN_DEPS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/clang/tools/clang-scan-deps)
set(LLVM_TARGET_DEFINITIONS ${CLANG_SCAN_DEPS_DIR}/Opts.td)
tablegen(LLVM Opts.inc -gen-opt-parser-defs EXTRA_INCLUDES ${CLANG_SCAN_DEPS_DIR})

add_custom_target(ObjcopyOptsTableGen DEPENDS ${TABLEGEN_OUTPUT})

file(GLOB PIECE_FAMILY_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/pieces/*.cpp")
list(REMOVE_ITEM PIECE_FAMILY_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/pieces/registry.cpp")
list(SORT PIECE_FAMILY_SOURCES)
set(TONIC_PIECE_FAMILIES "#include \"pieces/registry.h\"\n")
foreach(source IN LISTS PIECE_FAMILY_SOURCES)
    get_filename_component(stem "${source}" NAME_WE)
    string(APPEND TONIC_PIECE_FAMILIES "extern const PieceFamily pieceFamily_${stem};\n")
endforeach()
string(APPEND TONIC_PIECE_FAMILIES "const PieceFamily *const kPieceFamilies[] = {\n")
foreach(source IN LISTS PIECE_FAMILY_SOURCES)
    get_filename_component(stem "${source}" NAME_WE)
    string(APPEND TONIC_PIECE_FAMILIES "    &pieceFamily_${stem},\n")
endforeach()
string(APPEND TONIC_PIECE_FAMILIES "};\n")
list(LENGTH PIECE_FAMILY_SOURCES PIECE_FAMILY_COUNT)
string(APPEND TONIC_PIECE_FAMILIES "const size_t kPieceFamilyCount = ${PIECE_FAMILY_COUNT};\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/piece_families.cpp" "${TONIC_PIECE_FAMILIES}")

file(GLOB PIECE_RECIPE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/pieces/*.cpp")
list(SORT PIECE_RECIPE_SOURCES)

include(cmake/PieceIdentity.cmake)
tonic_piece_identity_inputs(PIECE_IDENTITY_INPUTS "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS)
string(SHA256 PIECE_IDENTITY_INPUT_LIST "${PIECE_IDENTITY_INPUTS}")
list(TRANSFORM PIECE_IDENTITY_INPUTS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/" OUTPUT_VARIABLE PIECE_IDENTITY_FILES)
option(TONIC_PINNED_LLVM "LLVM is the pinned commit as ./bootstrap and ./cross configure it" OFF)
set(PIECE_IDENTITY_LLVM "")
if(NOT TONIC_PINNED_LLVM)
    set(PIECE_IDENTITY_LLVM "${LLVM_INSTALL_PREFIX}" "${CLANG_INSTALL_PREFIX}" "${LLD_INSTALL_PREFIX}")
    list(REMOVE_DUPLICATES PIECE_IDENTITY_LLVM)
    tonic_llvm_libraries(PIECE_IDENTITY_LLVM_LIBRARIES "${PIECE_IDENTITY_LLVM}")
    list(APPEND PIECE_IDENTITY_FILES ${PIECE_IDENTITY_LLVM_LIBRARIES})
endif()
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/piece_identity.cpp"
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}" -DOUTPUT=piece_identity.cpp
        "-DINPUT_LIST=${PIECE_IDENTITY_INPUT_LIST}" "-DLLVM_PREFIXES=${PIECE_IDENTITY_LLVM}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PieceIdentity.cmake"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS ${PIECE_IDENTITY_FILES} cmake/PieceIdentity.cmake
    VERBATIM)

# mimalloc readme.md:569-580. Its malloc definitions must precede libc.
set(TONIC_MIMALLOC_OBJECT "" CACHE FILEPATH "Static malloc override built by ./cross for Linux")
add_executable(tonic
    ${TONIC_MIMALLOC_OBJECT}
    src/main.cpp
    src/driver.cpp
    src/linkers.cpp
    src/ios_inputs.cpp
    src/cache.cpp
    src/pieces.cpp
    ${PIECE_RECIPE_SOURCES}
    ${CMAKE_CURRENT_BINARY_DIR}/piece_families.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/piece_identity.cpp
    src/target.cpp
    src/target_table.cpp
    src/target_names.cpp
    src/target_flags.cpp
    src/android_stubs.cpp
    src/bsd_stubs.cpp
    src/host_target.cpp
    src/command_line.cpp
    src/compile_database.cpp
    src/libraries.cpp
    src/link.cpp
    src/windows_paths.cpp
    src/sysroot.cpp
    src/glibc_stubs.cpp
    src/glibc_symbols.cpp
    src/mingw_implibs.cpp
    src/ar_main.cpp
    src/objcopy_main.cpp
    src/scan_deps_main.cpp
    src/macos_jobs.cpp
    src/runtime_exports.cpp
    src/runtimes.cpp
    src/macos_bundle_info.cpp
    src/macos_unwind.cpp
    src/rc/ani.cpp
    src/rc/ast.cpp
    src/rc/bmp.cpp
    src/rc/cli.cpp
    src/rc/code_pages.cpp
    src/rc/comments.cpp
    src/rc/compile.cpp
    src/rc/cvtres.cpp
    src/rc/disjoint_code_page.cpp
    src/rc/errors.cpp
    src/rc/files.cpp
    src/rc/ico.cpp
    src/rc/lang.cpp
    src/rc/lex.cpp
    src/rc/literals.cpp
    src/rc/main.cpp
    src/rc/parse.cpp
    src/rc/preprocess.cpp
    src/rc/rc.cpp
    src/rc/res.cpp
    src/rc/source_mapping.cpp
    src/rc/utils.cpp
    src/rc/windows1252.cpp
    src/strong_symbols.cpp
    ${CLANG_DRIVER_DIR}/cc1_main.cpp
    ${CLANG_DRIVER_DIR}/cc1as_main.cpp
    ${CLANG_SCAN_DEPS_DIR}/ClangScanDeps.cpp
    ${LLVM_OBJCOPY_DIR}/llvm-objcopy.cpp
    ${LLVM_OBJCOPY_DIR}/ObjcopyOptions.cpp
    ${LLVM_DSYMUTIL_DIR}/dsymutil.cpp
    ${LLVM_DSYMUTIL_DIR}/BinaryHolder.cpp
    ${LLVM_DSYMUTIL_DIR}/DebugMap.cpp
    ${LLVM_DSYMUTIL_DIR}/DwarfLinkerForBinary.cpp
    ${LLVM_DSYMUTIL_DIR}/MachODebugMapParser.cpp
    ${LLVM_DSYMUTIL_DIR}/MachOUtils.cpp
    ${LLVM_DSYMUTIL_DIR}/RelocationMap.cpp
    ${LLVM_DSYMUTIL_DIR}/Reproducer.cpp
    ${LLVM_DSYMUTIL_DIR}/SwiftModule.cpp)
set_source_files_properties(src/macos_bundle_info.cpp PROPERTIES INCLUDE_DIRECTORIES ${LLVM_DSYMUTIL_DIR})
file(STRINGS llvm-project/lld/MachO/UnwindInfoSection.cpp unwind_sorts REGEX "[Ss]ort\\(")
list(TRANSFORM unwind_sorts REPLACE "\\(.*" "" OUTPUT_VARIABLE unwind_sorts)
if(NOT unwind_sorts STREQUAL "  llvm::sort;  llvm::sort")
    message(FATAL_ERROR "lld sorts its unwind entries differently; check src/macos_unwind.cpp")
endif()
set_source_files_properties(src/macos_unwind.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/lld;${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/libunwind/include")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/dsymutil-config/llvm/Config/config.h" CONTENT "")
set_source_files_properties(${LLVM_DSYMUTIL_DIR}/DwarfLinkerForBinary.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/dsymutil-config")

add_dependencies(tonic ObjcopyOptsTableGen)
target_include_directories(tonic PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/third-party/siphash/include)

if(NOT LLVM_ENABLE_RTTI)
    target_compile_options(tonic PRIVATE -fno-rtti)
endif()
if(NOT LLVM_ENABLE_EH)
    target_compile_options(tonic PRIVATE -fno-exceptions)
endif()
if(APPLE)
    # Match Zig build.zig:955 for inline definitions.
    target_compile_options(tonic PRIVATE -fvisibility-inlines-hidden)
    # AddLLVM.cmake:1538-1557 and Darwin.cpp:243-245. Keep out-of-line
    # symbols used by Clang frontend plugins live under -dead_strip.
    target_link_options(tonic PRIVATE -rdynamic)
elseif(MINGW)
    # Match llvm/cmake/modules/HandleLLVMOptions.cmake for recursive templates.
    target_link_options(tonic PRIVATE "LINKER:--stack,16777216")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(tonic PRIVATE "LINKER:-z,stack-size=16777216")
endif()

llvm_map_components_to_libnames(LLVM_LIBRARIES all dlltooldriver libdriver windowsdriver)
llvm_map_components_to_libnames(LLVM_OBJCOPY_LIBRARIES ObjCopy Option)
llvm_map_components_to_libnames(LLVM_DSYMUTIL_LIBRARIES DWARFLinker DWARFLinkerClassic DWARFLinkerParallel)

target_link_libraries(tonic PRIVATE
    ${LLVM_OBJCOPY_LIBRARIES}
    clangDependencyScanning
    clangTooling
    clangToolingCore
    clangToolingInclusions
    clangFormat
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
    ${LLVM_DSYMUTIL_LIBRARIES}
    ${LLVM_LIBRARIES})

option(TONIC_INSTRUMENT "Build the compiler that collects the IR profile" OFF)
set(TONIC_PROFDATA "" CACHE FILEPATH "Merged IR profile for the release compiler")
if(TONIC_INSTRUMENT OR TONIC_PROFDATA)
    if(TONIC_INSTRUMENT AND TONIC_PROFDATA)
        message(FATAL_ERROR "Choose either profile generation or profile use")
    endif()
    set(profile_options)
    if(MINGW)
        # The upstream Windows bootstrap forces malloc out of LLVMSupport
        # with /INCLUDE:malloc. The GNU driver needs the linker spelling.
        target_link_options(tonic PRIVATE "LINKER:-u,malloc")
    elseif(NOT WIN32)
        list(APPEND profile_options -flto=thin)
    endif()
    if(TONIC_INSTRUMENT)
        include(cmake/ProfileRuntime.cmake)
        list(APPEND profile_options -fprofile-generate)
    else()
        if(NOT EXISTS "${TONIC_PROFDATA}")
            message(FATAL_ERROR "Missing profile ${TONIC_PROFDATA}")
        endif()
        list(APPEND profile_options "-fprofile-instr-use=${TONIC_PROFDATA}")
    endif()
    target_compile_options(tonic PRIVATE ${profile_options})
    target_link_options(tonic PRIVATE ${profile_options})
endif()

install(TARGETS tonic RUNTIME DESTINATION .)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS cmake/linker-names.txt)
file(STRINGS cmake/linker-names.txt tool_names)
list(APPEND tool_names clang-scan-deps "clang-scan-deps-${LLVM_VERSION_MAJOR}.${LLVM_VERSION_MINOR}")
list(JOIN tool_names "\n" tool_name_lines)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/tool-names.txt" CONTENT "${tool_name_lines}\n" NEWLINE_STYLE LF)
if(WIN32)
    target_sources(tonic PRIVATE src/windows_strdup.cpp)
    add_executable(linker-wrapper src/linker_wrapper.c)
    add_dependencies(tonic linker-wrapper)
    foreach(name IN LISTS tool_names)
        add_custom_command(TARGET linker-wrapper POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:linker-wrapper>" "$<TARGET_FILE_DIR:linker-wrapper>/${name}.exe")
        install(PROGRAMS "$<TARGET_FILE_DIR:linker-wrapper>/${name}.exe" DESTINATION .)
    endforeach()
else()
    foreach(name IN LISTS tool_names)
        add_custom_command(TARGET tonic POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E create_symlink tonic "$<TARGET_FILE_DIR:tonic>/${name}")
        install(FILES "$<TARGET_FILE_DIR:tonic>/${name}" DESTINATION .)
    endforeach()
endif()

add_executable(cache-test-exe tests/cache.cpp src/cache.cpp)
set_target_properties(cache-test-exe PROPERTIES OUTPUT_NAME cache-test RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/test-bin)
target_include_directories(cache-test-exe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/third-party/siphash/include)
target_compile_definitions(cache-test-exe PRIVATE TONIC_CACHE_TEST_BUILD=1)
if(NOT LLVM_ENABLE_RTTI)
    target_compile_options(cache-test-exe PRIVATE -fno-rtti)
endif()
if(NOT LLVM_ENABLE_EH)
    target_compile_options(cache-test-exe PRIVATE -fno-exceptions)
endif()
llvm_map_components_to_libnames(CACHE_TEST_LLVM_LIBRARIES support)
target_link_libraries(cache-test-exe PRIVATE ${CACHE_TEST_LLVM_LIBRARIES})
add_custom_target(cache-test
    COMMAND python3 -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/cache.py $<TARGET_FILE:cache-test-exe>
    DEPENDS cache-test-exe
    USES_TERMINAL)

add_executable(piece-runner-exe tests/piece-runner.cpp src/cache.cpp src/pieces.cpp src/runtime_exports.cpp src/strong_symbols.cpp)
set_target_properties(piece-runner-exe PROPERTIES OUTPUT_NAME piece-runner RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/test-bin)
target_include_directories(piece-runner-exe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/llvm-project/third-party/siphash/include)
target_compile_definitions(piece-runner-exe PRIVATE TONIC_CACHE_TEST_BUILD=1)
if(NOT LLVM_ENABLE_RTTI)
    target_compile_options(piece-runner-exe PRIVATE -fno-rtti)
endif()
if(NOT LLVM_ENABLE_EH)
    target_compile_options(piece-runner-exe PRIVATE -fno-exceptions)
endif()
llvm_map_components_to_libnames(PIECE_RUNNER_LLVM_LIBRARIES object support)
target_link_libraries(piece-runner-exe PRIVATE ${PIECE_RUNNER_LLVM_LIBRARIES})

option(TONIC_BUILD_TOOLS "Build the sysroot update tools" OFF)
if(TONIC_BUILD_TOOLS)
    add_subdirectory(tools)
endif()
