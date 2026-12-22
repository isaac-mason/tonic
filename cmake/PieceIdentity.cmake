function(tonic_piece_identity_inputs result source)
    file(GLOB_RECURSE inputs RELATIVE "${source}" ${ARGN}
        "${source}/src/*.cpp"
        "${source}/src/*.h"
        "${source}/src/*.def"
        "${source}/src/*.inc"
        "${source}/src/*.td"
        "${source}/tools/pieces/*.inputs"
        "${source}/patches/*.patch")
    list(APPEND inputs CMakeLists.txt)
    list(SORT inputs)
    set(${result} "${inputs}" PARENT_SCOPE)
endfunction()

function(tonic_piece_identity result source)
    tonic_piece_identity_inputs(inputs "${source}")
    set(listing "")
    foreach(input IN LISTS inputs)
        file(READ "${source}/${input}" contents)
        string(REPLACE "\r\n" "\n" contents "${contents}")
        string(SHA256 digest "${contents}")
        string(APPEND listing "${input} ${digest}\n")
    endforeach()
    string(SHA256 identity "${listing}")
    set(${result} "${identity}" PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    tonic_piece_identity(identity "${SOURCE}")
    file(WRITE "${OUTPUT}" "extern const char *const kPieceIdentity = \"${identity}\";\n")
endif()
