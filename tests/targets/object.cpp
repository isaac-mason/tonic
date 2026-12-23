struct Base {
    virtual ~Base();
    virtual long double value() const = 0;
};

struct Derived : Base {
    double parts[3];
    long double value() const override { return static_cast<long double>(parts[0]) + parts[1] * parts[2]; }
};

Base::~Base() {}

extern void may_throw(int);
extern void take(Derived);
thread_local int count;

struct Guard {
    ~Guard() { ++count; }
};

int run(int value) {
    Guard guard;
    try {
        may_throw(value);
    } catch (int thrown) {
        return thrown + count;
    } catch (const Base &base) {
        return static_cast<int>(base.value());
    }
    Derived derived;
    derived.parts[0] = value;
    derived.parts[1] = derived.parts[2] = 2;
    take(derived);
    return count;
}
