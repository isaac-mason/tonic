#include <crt_externs.h>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <libkern/OSCacheControl.h>
#include <libproc.h>
#include <libunwind.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <pthread.h>
#include <pthread/spawn.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/qos.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/ucontext.h>
#include <sys/wait.h>
#include <unistd.h>

int __ulock_wait(uint32_t operation, void *address, uint64_t value, uint32_t timeout);
int __ulock_wake(uint32_t operation, void *address, uint64_t value);
ssize_t __getdirentries64(int file, void *buffer, size_t size, off_t *position);

enum { COMPARE_AND_WAIT = 1, WAKE_ALL = 0x100, NO_ERRNO = 0x1000000 };

static uint32_t word;
static volatile uintptr_t fault_counter;
static sigjmp_buf here;

int exported_by_name(void) { return 41; }
int not_exported(void) { return 40; }
int main(void);

static void *wake(void *unused) {
    __atomic_store_n(&word, 1, __ATOMIC_RELEASE);
    __ulock_wake(COMPARE_AND_WAIT | WAKE_ALL | NO_ERRNO, &word, 0);
    return unused;
}

static void on_fault(int signal, siginfo_t *information, void *context) {
    const ucontext_t *state = context;
    (void)signal;
    (void)information;
#if defined(__x86_64__)
    fault_counter = (uintptr_t)state->uc_mcontext->__ss.__rip;
#else
    fault_counter = (uintptr_t)arm_thread_state64_get_pc(state->uc_mcontext->__ss);
#endif
    siglongjmp(here, 1);
}

__attribute__((noinline)) static int finds_caller(void) {
    unw_context_t context;
    unw_cursor_t cursor;
    unw_proc_info_t caller;
    if (unw_getcontext(&context) || unw_init_local(&cursor, &context) || unw_step(&cursor) <= 0) return 0;
    return !unw_get_proc_info(&cursor, &caller) && caller.start_ip == (unw_word_t)(uintptr_t)main;
}

int main(void) {
    pthread_attr_t attributes;
    pthread_t thread;
    pthread_attr_init(&attributes);
    pthread_attr_set_qos_class_np(&attributes, QOS_CLASS_USER_INITIATED, 0);
    if (pthread_create(&thread, &attributes, wake, 0)) return 1;
    while (!__atomic_load_n(&word, __ATOMIC_ACQUIRE)) __ulock_wait(COMPARE_AND_WAIT | NO_ERRNO, &word, 0, 0);
    if (pthread_join(thread, 0)) return 2;

    int ends[2];
    if (pipe(ends)) return 3;
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t spawn;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&spawn);
    posix_spawnattr_setflags(&spawn, POSIX_SPAWN_CLOEXEC_DEFAULT);
    posix_spawnattr_set_qos_class_np(&spawn, QOS_CLASS_UTILITY);
    posix_spawn_file_actions_adddup2(&actions, ends[1], 1);
    char *arguments[] = {"sh", "-c", "echo x", 0};
    pid_t child;
    if (posix_spawn(&child, "/bin/sh", &actions, &spawn, arguments, *_NSGetEnviron())) return 4;
    close(ends[1]);
    char line[8] = {0};
    int status;
    if (read(ends[0], line, 7) != 2 || strcmp(line, "x\n") || waitpid(child, &status, 0) != child || status) return 5;

#if defined(__x86_64__)
    static const unsigned char code[] = {0xb8, 42, 0, 0, 0, 0xc3};
#else
    static const uint32_t code[] = {0x52800540, 0xd65f03c0};
#endif
    size_t size = (size_t)getpagesize();
    char *page = mmap(0, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    if (page == MAP_FAILED) return 6;
    if (__builtin_available(macOS 11.0, *)) pthread_jit_write_protect_np(0);
    memcpy(page, code, sizeof code);
    if (__builtin_available(macOS 11.0, *)) pthread_jit_write_protect_np(1);
    sys_icache_invalidate(page, sizeof code);
    if (((int (*)(void))page)() != 42) return 7;

    static char alternate[65536];
    stack_t stack = {.ss_sp = alternate, .ss_size = sizeof alternate};
    struct sigaction action = {.sa_sigaction = on_fault, .sa_flags = SA_SIGINFO | SA_ONSTACK};
    if (sigaltstack(&stack, 0) || sigaction(SIGSEGV, &action, 0) || sigaction(SIGBUS, &action, 0)) return 8;
    volatile char *constant = mmap(0, size, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (constant == MAP_FAILED) return 9;
    if (!sigsetjmp(here, 1)) *constant = 0;
    if (!fault_counter) return 10;

    struct rusage_info_v4 usage;
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&usage)) return 11;
    uint64_t memory = 0;
    size_t length = sizeof memory;
    if (sysctlbyname("hw.memsize", &memory, &length, 0, 0) || !memory) return 12;
    mach_task_basic_info_data_t information;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&information, &count) || !information.resident_size) return 13;
    if (task_set_exception_ports(mach_task_self(), 0, MACH_PORT_NULL, EXCEPTION_DEFAULT, 0)) return 14;
    char path[PATH_MAX];
    uint32_t capacity = sizeof path;
    struct stat file;
    if (_NSGetExecutablePath(path, &capacity) || stat(path, &file) || file.st_size == 0) return 15;
    DIR *directory = opendir("/usr");
    struct dirent *entry;
    int libraries = 0;
    if (!directory) return 16;
    while ((entry = readdir(directory))) libraries += entry->d_type == DT_DIR && !strcmp(entry->d_name, "lib");
    closedir(directory);
    if (libraries != 1) return 17;
    static _Alignas(struct dirent) char entries[8192];
    off_t position = 0;
    int folder = open("/usr", O_RDONLY | O_DIRECTORY);
    if (folder < 0 || __getdirentries64(folder, entries, sizeof entries, &position) <= 0 || close(folder)) return 20;

    if (!finds_caller()) return 18;

    int (*found)(void) = (int (*)(void))dlsym(RTLD_MAIN_ONLY, "exported_by_name");
    if (!found || found() != 41 || dlsym(RTLD_MAIN_ONLY, "not_exported")) return 19;
    printf("system passed\n");
    return 0;
}
