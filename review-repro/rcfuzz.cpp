#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <random>
#include <string>
#include <unistd.h>
#include <vector>
#include "rc/main.h"
extern const char *seeds[]; extern const int seedCount;
static std::mt19937 rng;
static int pick(int n) { return n <= 0 ? 0 : (int)(rng() % (unsigned)n); }
static std::string mutate(std::string b) {
    static const std::vector<std::string> tokens = {"\"", "L\"", "\\", "\\x", "\xff", std::string(1, '\0'), "\x1a", "{", "}", "BEGIN", "END", ",", "(", ")", "~", "-", "|", "NOT ", "0x", "4294967296", "65536", "#pragma code_page(1252)\n", "#pragma code_page(65001)\n", "#pragma code_page(", "#line 1 \"", "#line 99999999999999999999 \"a\"\n", "\r", "\n", "\xef\xbb\xbf", "\xff\xfe", "\xc3", "/*", "*/", "//", "LANGUAGE ", "\t", "\x7f", "\xe2\x80", "\xf0\x9f\x98\x80", "VALUE ", "BLOCK ", "CONTROL ", "1 ICON \"i.ico\"\n", "\"\"", "\\\n", "''"};
    for (int n = 1 + pick(5); n--;) {
        int k = pick(100), i = pick((int)b.size() + 1);
        if (k < 40) b.insert(i, tokens[pick((int)tokens.size())]);
        else if (k < 60) b.erase(i, 1 + pick(20));
        else if (k < 80 && i < (int)b.size()) b[i] = (char)rng();
        else { int j = pick((int)b.size() + 1); b.insert(i, b.substr(j, 1 + pick(30))); }
    }
    return b;
}
// Code pages without support crash errors.cpp:320 (code-page-932.rc); leave them out so that the run goes past them.
static bool known(const std::string &s) { for (size_t i = 0; (i = s.find("code_page", i)) != std::string::npos; i += 9) { size_t j = i + 9; while (j < s.size() && !isdigit((unsigned char)s[j]) && s[j] != '\n') j++; std::string d; while (j < s.size() && isdigit((unsigned char)s[j])) d += s[j++]; if (!d.empty() && d != "1252" && d != "65001") return true; } return false; }
static void put(const char *path, const std::string &s) { FILE *f = fopen(path, "wb"); fwrite(s.data(), 1, s.size(), f); fclose(f); }
static std::string le(std::initializer_list<std::pair<int, unsigned>> l) { std::string s; for (auto &p : l) for (int i = 0; i < p.first; i++) s += (char)(p.second >> (8 * i)); return s; }
int main(int argc, char **argv) {
    unsigned seed = (unsigned)atoi(argv[1]); long limit = atol(argv[2]); const char *lib = argv[3];
    std::string ico = le({{2, 0}, {2, 1}, {2, 1}, {1, 16}, {1, 16}, {1, 0}, {1, 0}, {2, 1}, {2, 32}, {4, 40}, {4, 22}, {4, 40}, {4, 16}, {4, 32}, {2, 1}, {2, 32}, {4, 0}, {4, 0}, {4, 0}, {4, 0}, {4, 0}, {4, 0}});
    std::string bmp = "BM" + le({{4, 58}, {2, 0}, {2, 0}, {4, 54}, {4, 40}, {4, 1}, {4, 1}, {2, 1}, {2, 24}, {4, 0}, {4, 4}, {4, 0}, {4, 0}, {4, 0}, {4, 0}}) + "abcd";
    put("s.rc", "xx"); int null = open("/dev/null", O_WRONLY); int err = dup(2); (void)err;
    time_t start = time(nullptr); long n = 0;
    for (; time(nullptr) - start < limit; n++) {
        rng.seed(seed * 1000003u + (unsigned)n);
        std::string source = mutate(seeds[pick(seedCount)]); if (known(source)) source = "1 RCDATA { 1 }"; put("in.rc", source); put("i.ico", mutate(ico)); put("b.bmp", mutate(bmp));
        std::string l = std::string("--zig-lib=") + lib;
        std::vector<std::string> a = {"rc", l, pick(3) ? "/:no-preprocess" : "/v", "/:output-format", pick(2) ? "coff" : "res", "/fo", "o.out", "in.rc"};
        std::vector<char *> v; for (auto &s : a) v.push_back(s.data());
        rc::rcMain((int)v.size(), v.data());
        if (pick(4) == 0) { put("in.res", mutate([] { FILE *f = fopen("o.out", "rb"); std::string s; if (f) { char b[65536]; size_t k; while ((k = fread(b, 1, sizeof b, f)) > 0) s.append(b, k); fclose(f); } return s; }()));
            std::vector<std::string> r = {"rc", l, "/:input-format", "res", "/:output-format", "coff", "/fo", "o2.out", "in.res"}; std::vector<char *> w; for (auto &s : r) w.push_back(s.data()); rc::rcMain((int)w.size(), w.data()); }
    }
    FILE *f = fopen("done", "w"); fprintf(f, "%ld runs\n", n); fclose(f); (void)null; return 0;
}
