#include <pthread.h>

struct State {
    int cancel;
    int cleanups;
};

#ifdef __cplusplus
extern "C"
#endif
void *worker(void *data);
