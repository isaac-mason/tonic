#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdexcept>
#include <string>
#include "sockets.h"

static std::string first_address(const std::string &name) {
    addrinfo hints = {}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_flags = AI_NUMERICHOST;
    if (getaddrinfo(name.c_str(), nullptr, &hints, &found)) throw std::runtime_error(name);
    char text[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in *>(found->ai_addr)->sin_addr, text, sizeof text);
    freeaddrinfo(found);
    return text;
}

int resolve(const char *address) {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) return -1;
    int result = 0;
    try {
        result = first_address(address) == address;
    } catch (const std::runtime_error &error) {
        result = error.what() == std::string(address) ? 2 : 3;
    }
    WSACleanup();
    return result;
}
