__attribute__((import_module("env"), import_name("print"))) void print(const char *text, int length);
__attribute__((export_name("run"))) int run(void) {
    print("hello", 5);
    return 0;
}
