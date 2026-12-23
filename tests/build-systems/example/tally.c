#include <ctype.h>

static int tally_is_digit(unsigned char c) {
    return !!isdigit(c);
}

#ifdef _WIN32
__declspec(dllexport)
#endif
int digits(const char *s) {
    int n = 0;
    while (*s)
        n += tally_is_digit((unsigned char)*s++);
    return n;
}
