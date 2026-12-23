#include <ctype.h>

#ifdef _WIN32
__declspec(dllexport)
#endif
int digits(const char *s) {
    int n = 0;
    while (*s)
        n += !!isdigit((unsigned char)*s++);
    return n;
}
