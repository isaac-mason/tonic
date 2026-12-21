#include "test.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

#include "rc/main.h"

namespace {

int runRc(const std::vector<std::string> &args) {
    std::vector<char *> argv;
    std::vector<std::string> storage = args;
    argv.reserve(storage.size());
    for (std::string &arg : storage) argv.push_back(arg.data());
    return rc::rcMain(static_cast<int>(argv.size()), argv.data());
}

std::string readFile(const std::string &path) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return std::string();
    std::string out;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    std::fclose(f);
    return out;
}

void writeFile(const std::string &path, std::string_view data) {
    std::FILE *f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return;
    std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
}

} // namespace

TEST("rcMain no-preprocess compile") {
    char dir_template[] = "/tmp/tonic_rc_main_test_XXXXXX";
    char *dir_ptr = mkdtemp(dir_template);
    EXPECT_EQ(true, dir_ptr != nullptr);
    if (dir_ptr == nullptr) return;
    std::string dir(dir_ptr);
    std::string input = dir + "/x.rc";
    std::string output = dir + "/x.res";
    writeFile(input, "1 RCDATA { 1 }\n");

    int rc = runRc({
        "rc", "--zig-lib=" + dir, "/:auto-includes", "none",
        "/:no-preprocess", "/fo", output, "--", input,
    });
    EXPECT_EQ(0, rc);
    EXPECT_EQ(true, readFile(output).size() > 0);
    std::remove(input.c_str());
    std::remove(output.c_str());
    rmdir(dir.c_str());
}

TEST("rcMain missing input fails") {
    std::fflush(stderr);
    int saved = dup(STDERR_FILENO);
    std::FILE *capture = std::tmpfile();
    EXPECT_EQ(true, capture != nullptr);
    if (capture == nullptr || saved < 0) return;
    dup2(fileno(capture), STDERR_FILENO);
    int rc = runRc({"rc", "--zig-lib=.", "/:auto-includes", "none"});
    std::fflush(stderr);
    dup2(saved, STDERR_FILENO);
    close(saved);
    std::fclose(capture);
    EXPECT_EQ(1, rc);
}

TEST("rcMain no arguments prints usage") {
    std::fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    std::FILE *capture = std::tmpfile();
    EXPECT_EQ(true, capture != nullptr);
    if (capture == nullptr || saved < 0) return;
    dup2(fileno(capture), STDOUT_FILENO);
    char arg0[] = "rc";
    char *argv[] = {arg0, nullptr};
    int rc = rc::rcMain(1, argv);
    std::fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);
    std::rewind(capture);
    std::string out;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), capture)) > 0) out.append(buf, n);
    std::fclose(capture);
    EXPECT_EQ(1, rc);
    EXPECT_EQ(true, out.find("Usage: zig rc") != std::string::npos);
    EXPECT_EQ(true, out.find("/:no-preprocess") != std::string::npos);
}
