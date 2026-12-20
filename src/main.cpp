#include "driver.h"

#include <stdio.h>
#include <string.h>

extern "C" int tonic_ar_main(int, char **);
extern "C" int tonic_objcopy_main(int, char **);

namespace {

int usage() {
    fprintf(stderr, "usage: tonic <--version|cc|c++|ar|ranlib|dlltool|lib|objcopy|ld.lld|ld64.lld|lld-link|wasm-ld> [arguments]\n");
    return 1;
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
    return usage();
}
