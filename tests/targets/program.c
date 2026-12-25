#define _FILE_OFFSET_BITS 64
#define _TIME_BITS 64
#include "shared.h"

#include <math.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef EXPECTED_LDBL_MANT_DIG
#error "EXPECTED_LDBL_MANT_DIG is not defined"
#endif

_Static_assert(LDBL_MANT_DIG == EXPECTED_LDBL_MANT_DIG, "long double is not the format of this target");

static int faults;

static void check(int held, const char *what) {
    if (!held) {
        printf("fault: %s\n", what);
        faults++;
    }
}

__attribute__((constructor(102))) static void construct_program(void) {
    fputs("program constructed\n", stdout);
}

__attribute__((destructor(102))) static void destroy_program(void) {
    fputs("program destroyed\n", stdout);
}

static _Thread_local long program_value = 100;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static long total;

static void *work(void *argument) {
    int id = (int)(intptr_t)argument;
    check(program_value == 100 && library_thread_value() == 7, "thread-local does not start at its value");
    program_value = id;
    library_set_thread_value(id * 10);
    for (int step = 0; step < 1000; step++) {
        pthread_mutex_lock(&lock);
        total += id;
        pthread_mutex_unlock(&lock);
    }
    check(program_value == id && library_thread_value() == id * 10, "thread-local is shared between threads");
    return NULL;
}

static void threads(void) {
    pthread_t all[4];
    program_value = 5;
    library_set_thread_value(6);
    for (int index = 0; index < 4; index++) check(pthread_create(&all[index], NULL, work, (void *)(intptr_t)(index + 1)) == 0, "pthread_create");
    for (int index = 0; index < 4; index++) check(pthread_join(all[index], NULL) == 0, "pthread_join");
    check(total == 10000, "mutex total");
    check(program_value == 5 && library_thread_value() == 6, "thread-local of the main thread changed");
    printf("threads total=%ld\n", total);
}

static void mathematics(void) {
    volatile double two = 2, ten = 10;
    volatile float half = 0.5f;
    check(fabs(sqrt(two) * sqrt(two) - 2) < 1e-12, "sqrt");
    check(pow(two, ten) == 1024, "pow");
    check(fmod(ten, 3) == 1, "fmod");
    check(floorf(half) == 0 && ceilf(half) == 1, "floorf");
    check(llround(exp(log(ten))) == 10, "exp and log");
    printf("math %.6f %.6f\n", sqrt(two), sin(ten));
}

static void files_and_time(void) {
    check(sizeof(off_t) == 8, "off_t is not 64 bits");
    FILE *file = tmpfile();
    check(file != NULL, "tmpfile");
    if (file) {
        off_t far = getenv("TARGETS_NEAR_SEEK") ? (off_t)1 << 29 : (off_t)5 << 30;
        check(fseeko(file, far, SEEK_SET) == 0 && ftello(file) == far, "seek past 4 GiB");
        fclose(file);
    }
#if defined(__GLIBC__) && __SIZEOF_POINTER__ == 4 && !defined(__riscv) && !defined(__loongarch__)
#if !__GLIBC_PREREQ(2, 34)
    int time_is_wide = 0;
#else
    int time_is_wide = 1;
#endif
#else
    int time_is_wide = 1;
#endif
    check(!time_is_wide || sizeof(time_t) == 8, "time_t is not 64 bits");
    time_t now = time(NULL);
    struct tm *broken = gmtime(&now);
    check(broken != NULL && broken->tm_year >= 120, "the time of day");
    puts("files offsets=64");
}

static void structs(void) {
    struct int_float left = {3, 1.5f}, right = {4, 2.25f};
    struct int_float sum = add_int_float(left, right);
    check(sum.number == 7 && sum.fraction == 3.75f, "struct of int and float");
    struct two_doubles pair = {1.25, -2.5};
    struct two_doubles swapped = swap_doubles(pair);
    check(swapped.first == -2.5 && swapped.second == 1.25, "struct of two doubles");
    struct three_bytes bytes = {{1, 2, 3}};
    struct three_bytes reversed = reverse_bytes(bytes);
    check(reversed.bytes[0] == 3 && reversed.bytes[1] == 2 && reversed.bytes[2] == 1, "struct of three bytes");
    struct wide_and_narrow wide = {0x100000002LL, 'a'};
    struct wide_and_narrow negated = negate_wide(wide);
    check(negated.wide == -0x100000002LL && negated.narrow == 'b', "struct of 64 and 8 bits");
    struct four_floats floats = {{1, 2, 3, 4}};
    struct four_floats doubled = double_floats(floats);
    check(doubled.values[0] == 2 && doubled.values[3] == 8, "struct of four floats");
    struct with_long_double tagged = {1, 9.0L};
    struct with_long_double halved = halve_long_double(tagged);
    check(halved.tag == 2 && halved.value == 4.5L, "struct with a long double");
    struct large numbers = number_large(20);
    check(numbers.values[0] == 20 && numbers.values[11] == 31, "large struct");
    long double mixed = mix_arguments(1, 2.5L, 3, 4.25, 5, 6.5L, 7.5f, pair, 8, 9.25L);
    check(mixed == 45.75L, "mixed arguments");
    printf("structs %d %.2f %d %.2Lf\n", sum.number, (double)sum.fraction, numbers.values[11], mixed);
}

static void long_doubles(void) {
    volatile long double one = 1, three = 3;
    long double third = one / three;
    char text[64];
    check(snprintf(text, sizeof text, "%.6Lf", third) == 8 && strcmp(text, "0.333333") == 0, "printing a long double");
    check(strtold("2.5", NULL) == 2.5L, "strtold");
    check(fabsl(sqrtl(three) * sqrtl(three) - 3) < 1e-10L, "sqrtl");
    printf("long double %s %.3Lf\n", text, powl(three, 4));
}

static volatile sig_atomic_t child_status = -1;
static volatile sig_atomic_t child_sender;

static void on_child(int number, siginfo_t *information, void *context) {
    (void)number;
    (void)context;
    child_status = information->si_status;
    child_sender = information->si_pid;
}

#ifdef __OpenBSD__
static sigjmp_buf after_trap;
static void *volatile trap_address;

static void on_trap(int number, siginfo_t *information, void *context) {
    (void)number;
    (void)context;
    trap_address = information->si_addr;
    siglongjmp(after_trap, 1);
}
#endif

static void signals(void) {
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_sigaction = on_child;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    check(sigaction(SIGCHLD, &action, NULL) == 0, "sigaction");
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) _exit(7);
    check(child > 0, "fork");
    int status = 0;
    check(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 7, "waitpid");
    for (int step = 0; step < 1000 && child_status == -1; step++) usleep(1000);
#ifdef __OpenBSD__
    memset(&action, 0, sizeof action);
    action.sa_sigaction = on_trap;
    action.sa_flags = SA_SIGINFO;
    check(sigaction(SIGSEGV, &action, NULL) == 0, "sigaction");
    char *page = mmap(NULL, 1 << 16, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (sigsetjmp(after_trap, 1) == 0) *(volatile char *)(page + 24) = 1;
    check(trap_address == page + 24, "the information of a signal");
#else
    check(child_status == 7 && child_sender == child, "the information of a signal");
#endif
    printf("child %d\n", WEXITSTATUS(status));
}

int main(void) {
    check(library_counter_next() == 41, "the constructor of the library did not run");
    threads();
    mathematics();
    files_and_time();
    structs();
    long_doubles();
    signals();
    return faults != 0;
}
