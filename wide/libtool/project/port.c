#include <winsock2.h>
#include "sockets.h"

int network_port(int port) {
    return htons((u_short)port);
}
