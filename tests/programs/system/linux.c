#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <linux/perf_event.h>
#include <poll.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <ucontext.h>
#include <unistd.h>

extern char **environ;
static uint32_t word;
static long wrapped;
static volatile uintptr_t fault_counter;
static sigjmp_buf *resume;

long __real_syscall(long number, ...);
long __wrap_syscall(long number, void *address, long operation, long value, void *timeout, void *second, long third) {
    wrapped++;
    return __real_syscall(number, address, operation, value, timeout, second, third);
}

int exported_by_name(void) { return 41; }

static void *wake(void *unused) {
    __atomic_store_n(&word, 1, __ATOMIC_RELEASE);
    syscall(SYS_futex, &word, FUTEX_WAKE_PRIVATE, INT_MAX, 0, 0, 0);
    return unused;
}

static void on_fault(int signal, siginfo_t *information, void *context) {
    const ucontext_t *state = context;
    (void)signal;
    (void)information;
#if defined(__x86_64__)
    fault_counter = (uintptr_t)state->uc_mcontext.gregs[REG_RIP];
#else
    fault_counter = (uintptr_t)state->uc_mcontext.pc;
#endif
    siglongjmp(*resume, 1);
}

int main(void) {
    pthread_t thread;
    if (pthread_create(&thread, 0, wake, 0)) return 1;
    while (!__atomic_load_n(&word, __ATOMIC_ACQUIRE)) syscall(SYS_futex, &word, FUTEX_WAIT_PRIVATE, 0, 0, 0, 0);
    if (pthread_join(thread, 0) || !wrapped) return 2;

    int ends[2];
    if (pipe2(ends, O_CLOEXEC)) return 3;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], 1);
    posix_spawn_file_actions_addchdir_np(&actions, "/");
    char *arguments[] = {"sh", "-c", "pwd", 0};
    pid_t child;
    if (posix_spawn(&child, "/bin/sh", &actions, 0, arguments, environ)) return 4;
    close(ends[1]);
    struct pollfd ready = {ends[0], POLLIN, 0};
    char line[8] = {0};
    int status;
    if (poll(&ready, 1, 60000) != 1 || read(ends[0], line, 7) != 2 || strcmp(line, "/\n")) return 5;
    if (waitpid(child, &status, 0) != child || status) return 6;

    int file = memfd_create("system", MFD_CLOEXEC);
    if (file < 0 || ftruncate(file, 4096) || flock(file, LOCK_EX | LOCK_NB)) return 7;
#if defined(__x86_64__)
    static const unsigned char code[] = {0xb8, 42, 0, 0, 0, 0xc3};
#else
    static const uint32_t code[] = {0x52800540, 0xd65f03c0};
#endif
    char *page = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) return 8;
    memcpy(page, code, sizeof code);
    __builtin___clear_cache(page, page + sizeof code);
    if (mprotect(page, 4096, PROT_READ | PROT_EXEC)) return 9;
    if (((int (*)(void))page)() != 42) return 10;

    sigjmp_buf here;
    resume = &here;
    static char alternate[65536];
    stack_t stack = {.ss_sp = alternate, .ss_size = sizeof alternate};
    struct sigaction action = {.sa_sigaction = on_fault, .sa_flags = SA_SIGINFO | SA_ONSTACK};
    if (sigaltstack(&stack, 0) || sigaction(SIGSEGV, &action, 0)) return 11;
    if (!sigsetjmp(here, 1)) *(volatile char *)page = 0;
    if (!fault_counter) return 12;

    struct perf_event_attr event = {.type = PERF_TYPE_HARDWARE, .size = sizeof event, .inherit = 1, .inherit_thread = 1};
    struct rusage usage;
    struct utsname name;
    struct termios terminal;
    if (event.size < PERF_ATTR_SIZE_VER7 || getrusage(RUSAGE_THREAD, &usage) || uname(&name)) return 13;
    if (tcgetattr(file, &terminal) != -1 || errno != ENOTTY) return 14;
    DIR *directory = opendir("/");
    if (!directory || !readdir(directory) || closedir(directory)) return 15;

#if defined(EXPORTED)
    int (*found)(void) = (int (*)(void))dlsym(RTLD_DEFAULT, "exported_by_name");
    if (!found || found() != 41 || dlsym(RTLD_DEFAULT, "main")) return 16;
#endif
    printf("system passed\n");
    return 0;
}
