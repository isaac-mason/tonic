#include <stdio.h>
#include <windows.h>
#include "sockets.h"

int main(void) {
    const char *names[] = {"libport-0.dll", "libresolve-0.dll", "ws2_32.dll"};
    for (int i = 0; i < 3; i++) {
        if (!GetModuleHandleA(names[i])) {
            printf("%s is not loaded\n", names[i]);
            return 1;
        }
    }
    printf("port %d, valid %d, invalid %d\n", network_port(0x1234), resolve("127.0.0.1"), resolve("no such address"));
    return !(network_port(0x1234) == 0x3412 && resolve("127.0.0.1") == 1 && resolve("no such address") == 2);
}
