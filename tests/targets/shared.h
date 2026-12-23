#include <float.h>
#include <stdint.h>

struct int_float {
    int32_t number;
    float fraction;
};

struct two_doubles {
    double first;
    double second;
};

struct three_bytes {
    unsigned char bytes[3];
};

struct wide_and_narrow {
    int64_t wide;
    char narrow;
};

struct four_floats {
    float values[4];
};

struct with_long_double {
    char tag;
    long double value;
};

struct large {
    int32_t values[12];
};

struct int_float add_int_float(struct int_float left, struct int_float right);
struct two_doubles swap_doubles(struct two_doubles value);
struct three_bytes reverse_bytes(struct three_bytes value);
struct wide_and_narrow negate_wide(struct wide_and_narrow value);
struct four_floats double_floats(struct four_floats value);
struct with_long_double halve_long_double(struct with_long_double value);
struct large number_large(int32_t start);
long double mix_arguments(int first, long double second, char third, double fourth, long long fifth, long double sixth, float seventh,
                          struct two_doubles eighth, int ninth, long double tenth);
int library_counter_next(void);
int library_thread_value(void);
void library_set_thread_value(int value);
