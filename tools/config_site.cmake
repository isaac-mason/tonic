cmake_minimum_required(VERSION 3.20)

foreach(argument LLVM_SOURCE OUTPUT)
    if(NOT DEFINED ${argument})
        message(FATAL_ERROR "config_site: ${argument} is not set")
    endif()
    get_filename_component(${argument} "${${argument}}" ABSOLUTE)
endforeach()

set(_LIBCPP_ABI_VERSION 1)
set(_LIBCPP_ABI_NAMESPACE __1)
set(_LIBCPP_HARDENING_MODE_DEFAULT _LIBCPP_HARDENING_MODE_NONE)
set(_LIBCPP_ASSERTION_SEMANTIC_DEFAULT _LIBCPP_ASSERTION_SEMANTIC_HARDENING_DEPENDENT)
foreach(feature THREADS MONOTONIC_CLOCK FILESYSTEM RANDOM_DEVICE LOCALIZATION UNICODE WIDE_CHARACTERS)
    set(_LIBCPP_HAS_${feature} ON)
endforeach()
set(_LIBCPP_PSTL_BACKEND_SERIAL ON)
set(_LIBCPP_EXTRA_SITE_DEFINES "#define _LIBCPP_HAS_TERMINAL 1
#define _LIBCPP_HAS_NO_STD_MODULES 1
#if defined(__linux__)
#  undef _LIBCPP_HAS_TIME_ZONE_DATABASE
#  define _LIBCPP_HAS_TIME_ZONE_DATABASE 1
#  if defined(__ANDROID__)
#    undef _LIBCPP_ABI_NAMESPACE
#    define _LIBCPP_ABI_NAMESPACE __ndk1
#  elif !defined(__GLIBC__) && !defined(__GLIBC_MINOR__)
#    undef _LIBCPP_HAS_MUSL_LIBC
#    define _LIBCPP_HAS_MUSL_LIBC 1
#  endif
#endif")

configure_file("${LLVM_SOURCE}/libcxx/include/__config_site.in" "${OUTPUT}" NEWLINE_STYLE LF)
