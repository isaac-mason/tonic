AC_INIT([answer], [1.2.3])
AC_CONFIG_AUX_DIR([build-aux])
AC_CONFIG_MACRO_DIR([m4])
AC_CANONICAL_HOST
AM_INIT_AUTOMAKE([foreign subdir-objects])
AM_PROG_AR
LT_INIT([win32-dll])
AC_PROG_CC
AC_PROG_CXX
AC_CHECK_FUNCS([puts tonic_missing_function memfd_create kqueue _beginthreadex])
AC_CHECK_LIB([tonic_missing_library], [puts], [AC_MSG_ERROR([found a missing library])])
AC_CHECK_HEADERS([stdio.h tonic_missing.h])
AC_SEARCH_LIBS([sqrt], [m], [], [AC_MSG_ERROR([no sqrt])])
AC_CHECK_SIZEOF([void *])

expect() {
    test "x$2" = "x$3" || AC_MSG_ERROR([$1 is $2, expected $3])
}
linux=no macos=no windows=no
AS_CASE([$host_os], [linux*], [linux=yes], [darwin*], [macos=yes], [mingw*], [windows=yes])
expect puts "$ac_cv_func_puts" yes
expect tonic_missing_function "$ac_cv_func_tonic_missing_function" no
expect memfd_create "$ac_cv_func_memfd_create" $linux
expect kqueue "$ac_cv_func_kqueue" $macos
expect _beginthreadex "$ac_cv_func__beginthreadex" $windows
expect stdio.h "$ac_cv_header_stdio_h" yes
expect tonic_missing.h "$ac_cv_header_tonic_missing_h" no
expect sizeof "$ac_cv_sizeof_void_p" 8
AS_IF([test "x$enable_shared" = xyes], [
    expect "shared C library support" "$can_build_shared" yes
])
AC_CONFIG_FILES([Makefile])
AC_OUTPUT
