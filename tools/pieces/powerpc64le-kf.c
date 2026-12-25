typedef __int128 ti;
typedef unsigned __int128 tu;

#define ONE(result, name, parameter, target) \
    result target(parameter); \
    result name(parameter value) { return target(value); }
#define TWO(result, name, second, target) \
    result target(long double, second); \
    result name(long double a, second b) { return target(a, b); }

TWO(long double, __addkf3, long double, __addtf3)
TWO(long double, __subkf3, long double, __subtf3)
TWO(long double, __mulkf3, long double, __multf3)
TWO(long double, __divkf3, long double, __divtf3)
TWO(long double, __powikf2, int, __powitf2)
TWO(int, __eqkf2, long double, __eqtf2)
TWO(int, __nekf2, long double, __netf2)
TWO(int, __ltkf2, long double, __lttf2)
TWO(int, __lekf2, long double, __letf2)
TWO(int, __gtkf2, long double, __gttf2)
TWO(int, __gekf2, long double, __getf2)
TWO(int, __unordkf2, long double, __unordtf2)
ONE(long double, __extendsfkf2, float, __extendsftf2)
ONE(long double, __extenddfkf2, double, __extenddftf2)
ONE(float, __trunckfsf2, long double, __trunctfsf2)
ONE(double, __trunckfdf2, long double, __trunctfdf2)
ONE(int, __fixkfsi, long double, __fixtfsi)
ONE(long, __fixkfdi, long double, __fixtfdi)
ONE(ti, __fixkfti, long double, __fixtfti)
ONE(unsigned, __fixunskfsi, long double, __fixunstfsi)
ONE(unsigned long, __fixunskfdi, long double, __fixunstfdi)
ONE(tu, __fixunskfti, long double, __fixunstfti)
ONE(long double, __floatsikf, int, __floatsitf)
ONE(long double, __floatdikf, long, __floatditf)
ONE(long double, __floattikf, ti, __floattitf)
ONE(long double, __floatunsikf, unsigned, __floatunsitf)
ONE(long double, __floatundikf, unsigned long, __floatunditf)
ONE(long double, __floatuntikf, tu, __floatuntitf)
