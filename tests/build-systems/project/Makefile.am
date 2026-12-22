ACLOCAL_AMFLAGS = -I m4
lib_LTLIBRARIES = libanswer.la libfailure.la
libanswer_la_SOURCES = answer.c
libanswer_la_LDFLAGS = -no-undefined -version-info 1:0:0
libfailure_la_SOURCES = failure.cpp
libfailure_la_LDFLAGS = -no-undefined -version-info 1:0:0
bin_PROGRAMS = main
main_SOURCES = main.cpp
main_CXXFLAGS = -std=c++17
main_LDADD = libanswer.la libfailure.la
