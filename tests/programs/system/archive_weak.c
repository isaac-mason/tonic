__attribute__((weak)) int replaceable(void) { return 1; }
int only_in_archive(void) { return replaceable() + 1; }
