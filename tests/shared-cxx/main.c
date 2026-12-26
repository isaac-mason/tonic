#include <stdio.h>
#include <unwind.h>

#ifdef _WIN32
#define IMPORT __declspec(dllimport)
#else
#define IMPORT
#endif
IMPORT void raise_for_c(void);
IMPORT int catch_for_c(void (*function)(void));

static int cleaned, frames;

static void clean(int *value) { cleaned += *value; }

static void raise_past_cleanup(void) {
    __attribute__((cleanup(clean))) int value = 1;
    raise_for_c();
}

static _Unwind_Reason_Code count(struct _Unwind_Context *context, void *data) {
    (void)context;
    ++*(int *)data;
    return _URC_NO_REASON;
}

int main(void) {
    int caught = catch_for_c(raise_past_cleanup);
    _Unwind_Backtrace(count, &frames);
    if (!caught || cleaned != 1 || frames == 0) {
        printf("caught %d, cleaned %d, %d frames\n", caught, cleaned, frames);
        return 1;
    }
    puts("c ok");
    return 0;
}
