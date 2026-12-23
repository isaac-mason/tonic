typedef struct {
    char tag;
    long long wide;
    float single;
    double pair[2];
    long double extended;
} record;

_Thread_local int thread_value = 3;
extern _Thread_local long other_thread_value;
extern int external_data[];
extern record external_call(record value, int count, ...);
static const char *const words[] = {"one", "two", "three"};

record pass(record value) {
    value.extended = value.extended * value.single + value.pair[0];
    value.wide = value.wide / (value.tag + 1);
    return external_call(value, thread_value, value.extended, value.pair[1], value.wide);
}

long sum(long count) {
    long total = other_thread_value;
    for (long index = 0; index < count; index++) total += external_data[index] * thread_value;
    return total;
}

const char *word(unsigned index) { return words[index % 3]; }

double convert(unsigned long long value, double limit) {
    return (double)value + (unsigned long long)limit;
}

int pick(int choice) {
    switch (choice) {
    case 0: return 11;
    case 1: return 13;
    case 2: return 17;
    case 3: return 19;
    case 4: return 23;
    case 5: return 29;
    default: return 0;
    }
}

__attribute__((constructor)) static void start(void) { thread_value++; }
__attribute__((destructor)) static void stop(void) { thread_value--; }
