#include "driver.h"

#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "llvm/Support/FileSystem.h"
#include "rc/main.h"
#include "sysroot.h"

extern "C" int tonic_ar_main(int, char **);
extern "C" int tonic_objcopy_main(int, char **);

namespace {

int usage() {
    fprintf(stderr, "usage: tonic <--version|cc|c++|ar|ranlib|dlltool|lib|objcopy|ld.lld|ld64.lld|lld-link|wasm-ld|rc> [arguments]\n");
    return 1;
}

int rcExecutableMarker() {
    return 0;
}

}

int main(int argc, char **argv) {
    if (argc < 2) {
        return usage();
    }
    const char *command = argv[1];
    if (command[0] == '@' || (argc == 2 && strcmp(command, "--version") == 0) ||
        strcmp(command, "-cc1") == 0 || strcmp(command, "-cc1as") == 0) {
        return ccMain(argv[0], argc - 1, argv + 1, false);
    }
    if (strcmp(command, "cc") == 0) {
        return ccMain(argv[0], argc - 2, argv + 2, false);
    }
    if (strcmp(command, "c++") == 0) {
        return ccMain(argv[0], argc - 2, argv + 2, true);
    }
    if (strcmp(command, "ar") == 0 || strcmp(command, "ranlib") == 0 ||
        strcmp(command, "dlltool") == 0 || strcmp(command, "lib") == 0) {
        argv[1] = const_cast<char *>(command);
        return tonic_ar_main(argc - 1, argv + 1);
    }
    if (strcmp(command, "objcopy") == 0) {
        argv[1] = const_cast<char *>(command);
        return tonic_objcopy_main(argc - 1, argv + 1);
    }
    if (strcmp(command, "ld.lld") == 0 || strcmp(command, "ld64.lld") == 0 || strcmp(command, "lld-link") == 0 || strcmp(command, "wasm-ld") == 0) {
        return lldMain(argc - 1, argv + 1);
    }
    if (strcmp(command, "rc") == 0) {
        if (argc == 2) {
            return rcMain(1, argv + 1);
        }
        std::string executable = llvm::sys::fs::getMainExecutable(
            argv[0], reinterpret_cast<void *>(&rcExecutableMarker));
        std::vector<std::string> storage;
        storage.reserve(argc + 1);
        storage.emplace_back("rc");
        storage.push_back("--zig-lib=" + libraryDirectory(executable));
        for (int i = 2; i < argc; i++) {
            storage.emplace_back(argv[i]);
        }
        std::vector<char *> rc_argv;
        rc_argv.reserve(storage.size());
        for (std::string &arg : storage) {
            rc_argv.push_back(arg.data());
        }
        return rcMain(static_cast<int>(rc_argv.size()), rc_argv.data());
    }
    return usage();
}
