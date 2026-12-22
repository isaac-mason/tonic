#include "test.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "rc/compile.h"
#include "rc/preprocess.h"

namespace {

struct TempDir {
    std::string path;

    TempDir() {
        const char *base = std::getenv("TMPDIR");
        if (base == nullptr || base[0] == '\0') base = ".";
        std::string pattern = std::string(base) + "/tonic-rc-XXXXXX";
        std::vector<char> buffer(pattern.begin(), pattern.end());
        buffer.push_back('\0');
        char *created = mkdtemp(buffer.data());
        if (created != nullptr) path = created;
    }

    ~TempDir() {
        if (path.empty()) return;
        // Tests only create a handful of files in the directory.
        cleanup(path + "/main.rc");
        cleanup(path + "/sib.h");
        cleanup(path + "/missing.h");
        cleanup(path + "/first");
        cleanup(path + "/second");
        cleanup(path + "/a/h.h");
        cleanup(path + "/b/h.h");
        cleanup(path + "/a");
        cleanup(path + "/b");
        rmdir(path.c_str());
    }

    static void cleanup(const std::string &file) {
        std::remove(file.c_str());
    }

    std::string file(const char *name) const {
        return path + "/" + name;
    }
};

int makeDirectory(const std::string &path) {
#ifdef _WIN32
    return mkdir(path.c_str());
#else
    return mkdir(path.c_str(), 0700);
#endif
}

void writeFile(const std::string &path, const char *contents) {
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) return;
    std::fwrite(contents, 1, std::strlen(contents), file);
    std::fclose(file);
}

std::vector<std::string> baseArgs() {
    return {
        "arocc",
        "-E",
        "--comments",
        "-fuse-line-directives",
        "-fgnuc-version=4.2.1",
        "--target=x86_64-windows-msvc",
        "--emulate=msvc",
        "-nostdinc",
        "-DRC_INVOKED",
        "-D_WIN32",
    };
}

std::vector<std::string> withInput(std::vector<std::string> args, const std::string &input) {
    args.push_back(input);
    return args;
}

bool contains(const std::string &text, const std::string &needle) {
    return text.find(needle) != std::string::npos;
}

} // namespace

TEST("preprocess define and sibling include") {
    TempDir dir;
    writeFile(dir.file("main.rc"), "#define X 1\n#include \"sib.h\"\nX\n");
    writeFile(dir.file("sib.h"), "#define Y 2\nY\n");
    std::vector<std::string> argv = withInput(baseArgs(), dir.file("main.rc"));
    std::string output;
    std::string errors;
    EXPECT_EQ(true, rc::preprocess(argv, output, errors, nullptr));
    EXPECT_EQ(true, contains(output, "2"));
    EXPECT_EQ(true, contains(output, "1"));
    EXPECT_EQ(true, contains(output, "sib.h"));
    EXPECT_EQ(std::string(), errors);
}

TEST("preprocess -I search order") {
    TempDir dir;
    std::string firstDir = dir.file("a");
    std::string secondDir = dir.file("b");
    EXPECT_EQ(0, makeDirectory(firstDir));
    EXPECT_EQ(0, makeDirectory(secondDir));
    writeFile(firstDir + "/h.h", "FIRST\n");
    writeFile(secondDir + "/h.h", "SECOND\n");
    writeFile(dir.file("main.rc"), "#include <h.h>\n");

    {
        std::vector<std::string> argv = baseArgs();
        argv.push_back("-I");
        argv.push_back(firstDir);
        argv.push_back("-I");
        argv.push_back(secondDir);
        argv.push_back(dir.file("main.rc"));
        std::string output;
        std::string errors;
        EXPECT_EQ(true, rc::preprocess(argv, output, errors, nullptr));
        EXPECT_EQ(true, contains(output, "FIRST"));
        EXPECT_EQ(false, contains(output, "SECOND"));
    }
    {
        std::vector<std::string> argv = baseArgs();
        argv.push_back("-I");
        argv.push_back(secondDir);
        argv.push_back("-I");
        argv.push_back(firstDir);
        argv.push_back(dir.file("main.rc"));
        std::string output;
        std::string errors;
        EXPECT_EQ(true, rc::preprocess(argv, output, errors, nullptr));
        EXPECT_EQ(true, contains(output, "SECOND"));
        EXPECT_EQ(false, contains(output, "FIRST"));
    }
}

TEST("preprocess missing include error") {
    TempDir dir;
    writeFile(dir.file("main.rc"), "#include \"missing.h\"\n");
    std::vector<std::string> argv = withInput(baseArgs(), dir.file("main.rc"));
    std::string output;
    std::string errors;
    EXPECT_EQ(false, rc::preprocess(argv, output, errors, nullptr));
    EXPECT_EQ(true, contains(errors, ":1:10: fatal error: 'missing.h' not found"));
    EXPECT_EQ(true, contains(errors, "#include \"missing.h\""));
}

TEST("preprocess records dependencies") {
    TempDir dir;
    writeFile(dir.file("main.rc"), "#include \"sib.h\"\n");
    writeFile(dir.file("sib.h"), "int value;\n");
    std::vector<std::string> argv = withInput(baseArgs(), dir.file("main.rc"));
    rc::compile::Dependencies dependencies = rc::compile::Dependencies::init();
    std::string output;
    std::string errors;
    EXPECT_EQ(true, rc::preprocess(argv, output, errors, &dependencies));
    EXPECT_EQ(static_cast<size_t>(2), dependencies.list.size());
    if (dependencies.list.size() == 2) {
        EXPECT_EQ(dir.file("main.rc"), dependencies.list[0]);
        EXPECT_EQ(dir.file("sib.h"), dependencies.list[1]);
    }
    dependencies.deinit();
}

TEST("preprocess -D and -U") {
    TempDir dir;
    writeFile(dir.file("main.rc"), "FOO BAR\n");
    std::vector<std::string> argv = baseArgs();
    argv.push_back("-D");
    argv.push_back("FOO=7");
    argv.push_back("-D");
    argv.push_back("BAR");
    argv.push_back("-U");
    argv.push_back("BAR");
    argv.push_back(dir.file("main.rc"));
    std::string output;
    std::string errors;
    EXPECT_EQ(true, rc::preprocess(argv, output, errors, nullptr));
    EXPECT_EQ(true, contains(output, "7 BAR"));
}

TEST("preprocess keeps line directives and whitespace") {
    TempDir dir;
    writeFile(dir.file("main.rc"), "\n  spaced  line\n#define A 5\n  A  tail\n");
    std::vector<std::string> argv = withInput(baseArgs(), dir.file("main.rc"));
    std::string output;
    std::string errors;
    EXPECT_EQ(true, rc::preprocess(argv, output, errors, nullptr));
    EXPECT_EQ(true, contains(output, "#line 1 \""));
    EXPECT_EQ(true, contains(output, "  spaced  line\n"));
    EXPECT_EQ(true, contains(output, "  5  tail\n"));
}

TEST("preprocess diagnostic paths drop leading ./") {
    EXPECT_EQ(std::string("../zlib.h"), rc::normalizeDiagnosticPath("./../zlib.h"));
    EXPECT_EQ(std::string("h.h"), rc::normalizeDiagnosticPath("././h.h"));
    EXPECT_EQ(std::string("./"), rc::normalizeDiagnosticPath("./"));
    EXPECT_EQ(std::string("/abs/x.h"), rc::normalizeDiagnosticPath("/abs/x.h"));
}

TEST("preprocess diagnostics start with the first error and no summary") {
    TempDir dir;
    writeFile(dir.file("main.rc"), "#include \"missing.h\"\n");
    std::vector<std::string> argv = withInput(baseArgs(), dir.file("main.rc"));
    std::string output;
    std::string errors;
    EXPECT_EQ(false, rc::preprocess(argv, output, errors, nullptr));
    const size_t firstNewline = errors.find('\n');
    EXPECT_EQ(true, firstNewline != std::string::npos);
    EXPECT_EQ(true, errors.find(":1:10: fatal error: 'missing.h' not found\n") < firstNewline);
    EXPECT_EQ(false, contains(errors, "generated."));
}

TEST("preprocess argv errors") {
    std::vector<std::string> argv = {"arocc", "-E"};
    std::string output;
    std::string errors;
    EXPECT_EQ(false, rc::preprocess(argv, output, errors, nullptr));
    EXPECT_EQ(true, contains(errors, "no input files"));

    std::vector<std::string> empty;
    std::string emptyOutput;
    std::string emptyErrors;
    EXPECT_EQ(false, rc::preprocess(empty, emptyOutput, emptyErrors, nullptr));
}
