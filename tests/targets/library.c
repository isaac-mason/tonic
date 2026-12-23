#include "shared.h"

#include <stdio.h>

static _Thread_local int thread_value = 7;
static int counter;

__attribute__((constructor(101))) static void construct_library(void) {
    fputs("library constructed\n", stdout);
    counter = 40;
}

__attribute__((destructor(101))) static void destroy_library(void) {
    fputs("library destroyed\n", stdout);
}

struct int_float add_int_float(struct int_float left, struct int_float right) {
    struct int_float result = {left.number + right.number, left.fraction + right.fraction};
    return result;
}

struct two_doubles swap_doubles(struct two_doubles value) {
    struct two_doubles result = {value.second, value.first};
    return result;
}

struct three_bytes reverse_bytes(struct three_bytes value) {
    struct three_bytes result = {{value.bytes[2], value.bytes[1], value.bytes[0]}};
    return result;
}

struct wide_and_narrow negate_wide(struct wide_and_narrow value) {
    struct wide_and_narrow result = {-value.wide, (char)(value.narrow + 1)};
    return result;
}

struct four_floats double_floats(struct four_floats value) {
    for (int index = 0; index < 4; index++) value.values[index] *= 2;
    return value;
}

struct with_long_double halve_long_double(struct with_long_double value) {
    value.tag++;
    value.value /= 2;
    return value;
}

struct large number_large(int32_t start) {
    struct large result;
    for (int index = 0; index < 12; index++) result.values[index] = start + index;
    return result;
}

long double mix_arguments(int first, long double second, char third, double fourth, long long fifth, long double sixth, float seventh,
                          struct two_doubles eighth, int ninth, long double tenth) {
    return first + second + third + fourth + fifth + sixth + seventh + eighth.first + eighth.second + ninth + tenth;
}

int library_counter_next(void) { return ++counter; }
int library_thread_value(void) { return thread_value; }
void library_set_thread_value(int value) { thread_value = value; }
