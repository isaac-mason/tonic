#include <stdatomic.h>
#include <own.h>
#if __has_include(<stdio.h>)
#error the C library is found
#endif

extern int elsewhere;
static atomic_int count;
const char *file_name(void) { return __FILE__; }
int own_value(void) { return OWN + elsewhere + atomic_fetch_add(&count, 1); }
