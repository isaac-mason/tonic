#include <stddef.h>

namespace std {
struct nothrow_t {};
} // namespace std

#define OPERATOR __attribute__((visibility("default"), weak))

extern "C" {
void *wrap__Znwm(size_t size);
void *wrap__Znam(size_t size);
void *wrap__ZnwmRKSt9nothrow_t(size_t size, const std::nothrow_t &tag);
void *wrap__ZnamRKSt9nothrow_t(size_t size, const std::nothrow_t &tag);
void wrap__ZdlPv(void *block);
void wrap__ZdaPv(void *block);
void wrap__ZdlPvRKSt9nothrow_t(void *block, const std::nothrow_t &tag);
void wrap__ZdaPvRKSt9nothrow_t(void *block, const std::nothrow_t &tag);
}

OPERATOR void *operator new(size_t size) { return wrap__Znwm(size); }
OPERATOR void *operator new[](size_t size) { return wrap__Znam(size); }
OPERATOR void *operator new(size_t size, const std::nothrow_t &tag) noexcept { return wrap__ZnwmRKSt9nothrow_t(size, tag); }
OPERATOR void *operator new[](size_t size, const std::nothrow_t &tag) noexcept { return wrap__ZnamRKSt9nothrow_t(size, tag); }
OPERATOR void operator delete(void *block) noexcept { wrap__ZdlPv(block); }
OPERATOR void operator delete[](void *block) noexcept { wrap__ZdaPv(block); }
OPERATOR void operator delete(void *block, const std::nothrow_t &tag) noexcept { wrap__ZdlPvRKSt9nothrow_t(block, tag); }
OPERATOR void operator delete[](void *block, const std::nothrow_t &tag) noexcept { wrap__ZdaPvRKSt9nothrow_t(block, tag); }
