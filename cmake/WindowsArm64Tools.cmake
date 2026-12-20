# Only the native MSVC helper build includes this file. Its ARM64 optimizer
# exhausts its heap on the large generated AMDGPU instruction printer (C1002).
# Leave every other file and the compiler built by tonic at release settings.
cmake_language(DEFER CALL set_property
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/lib/Target/AMDGPU/MCTargetDesc/AMDGPUInstPrinter.cpp"
    TARGET_DIRECTORY LLVMAMDGPUDesc APPEND PROPERTY COMPILE_OPTIONS /Od /Ob0)
