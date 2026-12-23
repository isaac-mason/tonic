#include <stdio.h>
#include <string.h>

struct bases { void *text, *data, *function; };
void __register_frame(const void *);
const void *_Unwind_Find_FDE(const void *, struct bases *);

static int target(int x) { return x + 1; }

int main(void) {
    static _Alignas(8) unsigned char table[64] = {
        20, 0, 0, 0, 0, 0, 0, 0, 1, 'z', 'R', 0, 1, 0x78, 16, 1, 0, 0x0c, 7, 8, 0x90, 1, 0, 0,
        24, 0, 0, 0, 28, 0, 0, 0,
    };
    void *start = (void *)target;
    unsigned long size = 16;
    memcpy(table + 32, &start, 8);
    memcpy(table + 40, &size, 8);
    struct bases bases;
    __register_frame(table);
    const void *found = _Unwind_Find_FDE((char *)start + 1, &bases);
    puts(found == table + 24 ? "found" : "not found");
    return found != table + 24;
}
