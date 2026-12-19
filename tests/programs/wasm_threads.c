#include <stdint.h>
__attribute__((export_name("work"))) void work(volatile int *counter, int count) {
    for (int i = 0; i < count; i++) {
        __atomic_fetch_add(counter, 1, __ATOMIC_SEQ_CST);
    }
}
