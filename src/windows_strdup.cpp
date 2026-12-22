#include <cstdlib>

extern "C" char *_strdup(const char *text) {
    std::size_t size = __builtin_strlen(text) + 1;
    void *copy = std::malloc(size);
    return copy ? static_cast<char *>(__builtin_memcpy(copy, text, size)) : nullptr;
}

extern "C" char *strdup(const char *text) {
    return _strdup(text);
}

extern "C" {
extern char *(*const __imp__strdup)(const char *);
char *(*const __imp__strdup)(const char *) = _strdup;
}
