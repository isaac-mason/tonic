#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <ucontext.h>
#include <unistd.h>
static void where(const char *what, unsigned long at) {
    Dl_info info{};
    int found = dladdr(reinterpret_cast<void *>(at), &info);
    fprintf(stderr, "%s %#lx %s+%#lx %s\n", what, at, found && info.dli_fname ? info.dli_fname : "?", at - reinterpret_cast<unsigned long>(info.dli_fbase), found && info.dli_sname ? info.dli_sname : "?");
}
static void crashed(int number, siginfo_t *info, void *context) {
    auto *machine = &static_cast<ucontext_t *>(context)->uc_mcontext;
    fprintf(stderr, "signal %d code %d address %p\n", number, info->si_code, info->si_addr);
#if defined(__riscv)
    where("pc", machine->mc_gpregs.gp_sepc);
    where("ra", machine->mc_gpregs.gp_ra);
    unsigned long frame = machine->mc_gpregs.gp_s[0], stack = machine->mc_gpregs.gp_sp;
#else
    where("pc", machine->mc_gpregs.gp_elr);
    where("lr", machine->mc_gpregs.gp_lr);
    unsigned long frame = machine->mc_gpregs.gp_x[29], stack = machine->mc_gpregs.gp_sp;
#endif
    fprintf(stderr, "frame %#lx stack %#lx\n", frame, stack);
    for (int i = 0; i < 160; i++) {
        unsigned long word = reinterpret_cast<unsigned long *>(stack)[i];
        Dl_info held{};
        if (dladdr(reinterpret_cast<void *>(word), &held) && held.dli_fname) where("stack", word);
    }
    _exit(100);
}
__attribute__((constructor(101))) static void watch() {
    static char other[65536];
    stack_t stack{};
    stack.ss_sp = other;
    stack.ss_size = sizeof other;
    sigaltstack(&stack, nullptr);
    struct sigaction action{};
    action.sa_sigaction = crashed;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &action, nullptr);
    sigaction(SIGBUS, &action, nullptr);
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    fputs("started\n", stderr);
}
