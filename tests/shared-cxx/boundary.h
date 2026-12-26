#pragma once

#include <exception>
#include <iostream>
#include <locale>
#include <stdexcept>
#include <system_error>
#include <typeinfo>

#if defined(_WIN32) && defined(BUILD_LIBRARY)
#define API __declspec(dllexport)
#elif defined(_WIN32)
#define API __declspec(dllimport)
#else
#define API
#endif

API void raise_error(int kind);
API bool catch_callback(void (*callback)());
API const std::type_info &error_type();
API std::exception *make_error();
API bool rethrow_error();
API std::exception_ptr capture();
API int pending();
API std::error_code library_code();
API std::ostream *stream();
API void register_cleanup(int *count);
API std::locale current_locale();
extern "C" API void raise_for_c();
extern "C" API int catch_for_c(void (*function)());
