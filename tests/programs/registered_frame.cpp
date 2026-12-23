extern "C" {
void bridge(void (*)());
extern const char __start_registered[];
void __register_frame(const void *);
void __deregister_frame(const void *);
struct Bases { void *text, *data, *function; };
const void *_Unwind_Find_FDE(const void *, Bases *);
}
asm(".pushsection registered,\"a\",%progbits\n.long 0\n.popsection");
static bool found() {
    Bases bases{};
    return _Unwind_Find_FDE(reinterpret_cast<const void *>(bridge), &bases) != nullptr;
}
int main() {
    if (found()) return 1;
    __register_frame(__start_registered);
    if (!found()) return 2;
    int caught = 0;
    try {
        bridge([] { throw 42; });
    } catch (int n) {
        caught = n;
    }
    __deregister_frame(__start_registered);
    return caught == 42 && !found() ? 0 : 3;
}
