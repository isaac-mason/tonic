#include "tool_support.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <sys/types.h>

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

using namespace tool;

namespace {

struct Options {
    std::string tonic;
    std::string repo;
    std::string llvmSource;
    std::string target;
    std::string out;
    std::string scratch;
    std::string cmake = "cmake";
    int jobs = 4;
};

Options options;

std::string quote(const std::vector<std::string> &arguments) {
    std::string text;
    for (const std::string &argument : arguments) {
        text += text.empty() ? "" : " ";
        text += argument;
    }
    return text;
}

int run_process(const std::vector<std::string> &arguments) {
    std::vector<char *> argv;
    for (const std::string &argument : arguments) {
        argv.push_back(const_cast<char *>(argument.c_str()));
    }
    argv.push_back(nullptr);
    pid_t pid;
    if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ) != 0) {
        return 127;
    }
    int wait_status = 0;
    waitpid(pid, &wait_status, 0);
    return WIFEXITED(wait_status) ? WEXITSTATUS(wait_status) : 128;
}

void run_checked(const std::vector<std::string> &arguments) {
    if (run_process(arguments) != 0) {
        fatal("failed: " + quote(arguments));
    }
}

struct Compile {
    std::string source;
    std::string object;
    std::vector<std::string> flags;
};

void run_parallel(const std::vector<std::function<void()>> &tasks) {
    std::atomic<size_t> next{0};
    std::vector<std::thread> workers;
    for (int index = 0; index < options.jobs; index++) {
        workers.emplace_back([&] {
            for (;;) {
                size_t task = next.fetch_add(1);
                if (task >= tasks.size()) {
                    return;
                }
                tasks[task]();
            }
        });
    }
    for (std::thread &worker : workers) {
        worker.join();
    }
}

std::string libc_path(const std::string &relative) {
    return options.repo + "/lib/libc/" + relative;
}

std::string work_directory(const std::string &name) {
    std::string directory = options.scratch + "/" + options.target + "/" + name;
    fs::remove_all(directory);
    fs::create_directories(directory);
    return directory;
}

std::string piece_target(const std::string &target) {
    return ends_with(target, "-macos") ? target + ".11.0" : target;
}

std::vector<std::string> compiler_command(const std::string &target) {
    return {options.tonic, "cc", "-target", piece_target(target)};
}

std::vector<std::string> read_list(const std::string &name) {
    std::vector<std::string> lines;
    std::string text;
    if (!read_file(options.repo + "/tools/pieces/" + name, text)) {
        fatal("unable to read " + name);
    }
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = trim(text.substr(start, end - start));
        if (!line.empty()) {
            lines.push_back(line);
        }
        start = end + 1;
    }
    return lines;
}

void compile_all(const std::string &target, std::vector<Compile> &compiles) {
    std::vector<std::function<void()>> tasks;
    for (const Compile &compile : compiles) {
        tasks.push_back([&compile, &target] {
            std::vector<std::string> command = compiler_command(target);
            command.push_back("-c");
            for (const std::string &flag : compile.flags) {
                command.push_back(flag);
            }
            command.push_back(compile.source);
            command.push_back("-o");
            command.push_back(compile.object);
            if (run_process(command) != 0) {
                warn("failed: " + quote(command));
                _exit(1);
            }
        });
    }
    run_parallel(tasks);
}

std::string lower_case(std::string text) {
    for (char &character : text) {
        character = static_cast<char>(tolower(static_cast<unsigned char>(character)));
    }
    return text;
}

std::string object_name(const std::string &source, std::set<std::string> &used) {
    fs::path path(source);
    std::string name = path.stem().string();
    if (used.count(lower_case(name))) {
        name = path.parent_path().filename().string() + "_" + name;
    }
    for (int counter = 2; used.count(lower_case(name)); counter++) {
        name = path.stem().string() + "_" + std::to_string(counter);
    }
    used.insert(lower_case(name));
    return name + ".o";
}

void make_archive(const std::string &archive, const std::vector<Compile> &compiles) {
    fs::remove(archive);
    std::vector<std::string> command = {options.tonic, "ar", "crsD", archive};
    for (const Compile &compile : compiles) {
        command.push_back(compile.object);
    }
    run_checked(command);
}

std::string flag_value(const std::string &name, int argc, char **argv, int &index) {
    if (index + 1 >= argc) {
        fatal("missing value for " + name);
    }
    return argv[++index];
}

struct Platform {
    std::string arch;
    std::string os;
    std::string abi;
    int major = 0;
    int minor = 0;
};

Platform parse_platform(const std::string &name) {
    Platform platform;
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t dash = name.find('-', start);
        if (dash == std::string::npos) {
            parts.push_back(name.substr(start));
            break;
        }
        parts.push_back(name.substr(start, dash - start));
        start = dash + 1;
    }
    platform.arch = parts[0];
    if (parts.size() > 1) {
        platform.os = parts[1];
    }
    if (parts.size() > 2) {
        platform.abi = parts[2];
    }
    size_t dot = platform.abi.find('.');
    if (dot != std::string::npos) {
        std::string version = platform.abi.substr(dot + 1);
        platform.abi = platform.abi.substr(0, dot);
        platform.major = atoi(version.c_str());
        size_t second = version.find('.');
        platform.minor = second == std::string::npos ? 0 : atoi(version.c_str() + second + 1);
    }
    return platform;
}

std::vector<std::string> common_flags(const Platform &platform, bool pic, bool function_sections = true) {
    std::vector<std::string> flags;
    flags.push_back(pic ? "-fPIE" : "-fno-PIE");
    flags.push_back(pic ? "-fPIC" : "-fno-PIC");
    flags.push_back("-O2");
    if (platform.arch == "x86_64") {
        flags.push_back("-mred-zone");
    }
    flags.push_back("-fomit-frame-pointer");
    flags.push_back("-fno-stack-protector");
    flags.push_back(function_sections ? "-ffunction-sections" : "-fno-function-sections");
    flags.push_back("-fdata-sections");
    flags.push_back("-fasynchronous-unwind-tables");
    flags.push_back("-ffile-prefix-map=" + options.repo + "=.");
    flags.push_back("-ffile-prefix-map=" + options.llvmSource + "=llvm-project");
    return flags;
}

std::string musl_arch_headers(const Platform &platform) {
    return platform.arch;
}

bool is_musl_arch_name(const std::string &name) {
    static const char *const names[] = {"aarch64", "arm", "generic", "hexagon", "i386", "loongarch64", "m68k", "microblaze", "mips", "mips64", "mipsn32", "or1k", "powerpc", "powerpc64", "riscv32", "riscv64", "s390x", "sh", "x32", "x86_64"};
    for (const char *candidate : names) {
        if (name == candidate) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> musl_flags(const Platform &platform, bool optimize_three) {
    std::string arch = platform.arch;
    std::string musl = libc_path("musl");
    std::vector<std::string> flags = {
        "-std=c99", "-ffreestanding", "-fexcess-precision=standard", "-frounding-math", "-ffp-contract=off", "-fno-strict-aliasing", "-Wa,--noexecstack", "-D_XOPEN_SOURCE=700",
        "-I", musl + "/arch/" + arch,
        "-I", musl + "/arch/generic",
        "-I", musl + "/src/include",
        "-I", musl + "/src/internal",
        "-I", musl + "/include",
        "-I", libc_path("include/" + musl_arch_headers(platform) + "-linux-musl"),
        "-I", libc_path("include/generic-musl"),
        optimize_three ? "-O3" : "-Os",
        "-Qunused-arguments", "-w",
    };
    return flags;
}

void build_musl(const Platform &platform) {
    std::string out = options.out + "/" + options.target;
    fs::create_directories(out);
    std::string work = work_directory("musl");
    std::string target = options.target;

    for (int variant = 0; variant < 3; variant++) {
        const char *source_name[] = {"crt1", "rcrt1", "Scrt1"};
        bool pic = variant != 0;
        std::vector<std::string> flags = common_flags(platform, pic);
        flags.push_back("-fno-builtin");
        std::vector<std::string> musl = musl_flags(platform, false);
        flags.insert(flags.end(), musl.begin(), musl.end());
        flags.push_back("-DCRT");
        std::vector<Compile> compiles = {{libc_path(std::string("musl/crt/") + source_name[variant] + ".c"), out + "/" + source_name[variant] + ".o", flags}};
        compile_all(target, compiles);
    }

    std::string musl_root = libc_path("musl");
    std::vector<std::string> source_directories;
    for (const fs::directory_entry &entry : fs::directory_iterator(musl_root + "/src")) {
        if (entry.is_directory()) {
            source_directories.push_back("src/" + entry.path().filename().string());
        }
    }
    source_directories.push_back("src/malloc/mallocng");
    std::sort(source_directories.begin(), source_directories.end());

    std::vector<std::string> base_sources;
    std::vector<std::string> arch_sources;
    std::set<std::string> replaced;
    for (const std::string &directory : source_directories) {
        std::vector<std::string> base;
        for (const fs::directory_entry &entry : fs::directory_iterator(musl_root + "/" + directory)) {
            if (entry.is_regular_file() && entry.path().extension() == ".c") {
                base.push_back(directory + "/" + entry.path().filename().string());
            }
        }
        std::sort(base.begin(), base.end());
        base_sources.insert(base_sources.end(), base.begin(), base.end());
        std::string arch_directory = musl_root + "/" + directory + "/" + platform.arch;
        if (!fs::is_directory(arch_directory)) {
            continue;
        }
        std::vector<std::string> arch;
        for (const fs::directory_entry &entry : fs::directory_iterator(arch_directory)) {
            std::string extension = entry.path().extension().string();
            if (entry.is_regular_file() && (extension == ".c" || extension == ".s" || extension == ".S")) {
                arch.push_back(directory + "/" + platform.arch + "/" + entry.path().filename().string());
                replaced.insert(directory + "/" + entry.path().stem().string());
            }
        }
        std::sort(arch.begin(), arch.end());
        arch_sources.insert(arch_sources.end(), arch.begin(), arch.end());
    }
    std::vector<std::string> selected;
    for (const std::string &source : base_sources) {
        std::string stem = source.substr(0, source.size() - 2);
        if (!replaced.count(stem)) {
            selected.push_back(source);
        }
    }
    selected.insert(selected.end(), arch_sources.begin(), arch_sources.end());

    for (int variant = 0; variant < 2; variant++) {
        bool pic = variant == 1;
        std::string objects = work + (pic ? "/pic" : "/static");
        fs::create_directories(objects);
        std::vector<Compile> compiles;
        std::set<std::string> used;
        for (const std::string &source : selected) {
            bool three = ends_with(source, ".c") && fs::path(source).parent_path().parent_path() == "src" && (starts_with(source, "src/string/") || starts_with(source, "src/internal/") || starts_with(source, "src/malloc/"));
            std::vector<std::string> flags = common_flags(platform, pic);
            flags.push_back("-fno-builtin");
            std::vector<std::string> musl = musl_flags(platform, three);
            flags.insert(flags.end(), musl.begin(), musl.end());
            compiles.push_back({libc_path("musl/" + source), objects + "/" + object_name(source, used), flags});
        }
        compile_all(target, compiles);
        make_archive(out + (pic ? "/libc_pic.a" : "/libc.a"), compiles);
    }

    {
        std::string family = platform.arch == "x86_64" ? "x86" : platform.arch;
        std::vector<std::string> flags = common_flags(platform, true);
        flags.push_back("-DPTR64");
        flags.push_back("-DARCH_" + platform.arch);
        flags.push_back("-DFAMILY_" + family);
        std::vector<Compile> stub = {{libc_path("musl/libc.S"), work + "/libc_so.o", flags}};
        compile_all(target, stub);
        fs::remove(out + "/libc.so");
        run_checked({options.tonic, "ld.lld", "-shared", "-soname", "libc.so", "-o", out + "/libc.so", stub[0].object});
    }
}

void add_arch_directories(std::vector<std::string> &flags, const Platform &platform, const std::string &directory, const char *nptl) {
    auto add = [&](const std::string &path) {
        flags.push_back("-I");
        flags.push_back(path);
    };
    if (platform.arch == "x86_64") {
        add(directory + "/x86_64" + (nptl ? std::string("/") + nptl : ""));
        add(directory + "/x86" + (nptl ? std::string("/") + nptl : ""));
    } else if (platform.arch == "aarch64") {
        add(directory + "/aarch64" + (nptl ? std::string("/") + nptl : ""));
    } else {
        fatal("unsupported glibc architecture " + platform.arch);
    }
}

std::vector<std::string> glibc_include_flags(const Platform &platform) {
    std::string glibc = libc_path("glibc");
    std::vector<std::string> flags;
    auto add = [&](const std::string &path) {
        flags.push_back("-I");
        flags.push_back(path);
    };
    add(glibc + "/include");
    add_arch_directories(flags, platform, glibc + "/sysdeps/unix/sysv/linux", nullptr);
    add_arch_directories(flags, platform, glibc + "/sysdeps", "nptl");
    add(glibc + "/sysdeps/unix/sysv/linux/generic");
    add(glibc + "/sysdeps/unix/sysv/linux/include");
    add(glibc + "/sysdeps/unix/sysv/linux");
    add(glibc + "/sysdeps/nptl");
    add(glibc + "/sysdeps/pthread");
    add(glibc + "/sysdeps/unix/sysv");
    add_arch_directories(flags, platform, glibc + "/sysdeps/unix", nullptr);
    add(glibc + "/sysdeps/unix");
    add_arch_directories(flags, platform, glibc + "/sysdeps", nullptr);
    add(glibc + "/sysdeps/generic");
    add(glibc);
    std::string header_arch = platform.arch == "x86_64" ? "x86" : platform.arch;
    add(libc_path("include/" + header_arch + "-linux-gnu"));
    add(libc_path("include/generic-glibc"));
    add(libc_path("include/" + header_arch + "-linux-any"));
    add(libc_path("include/any-linux-any"));
    return flags;
}

void build_glibc_variant(const Platform &platform, const std::string &variant, int minor) {
    std::string out = options.out + "/" + platform.arch + "-linux-gnu/" + variant;
    fs::create_directories(out);
    std::string work = work_directory(variant);
    std::string glibc = libc_path("glibc");
    std::string target = platform.arch + "-linux-gnu.2." + std::to_string(minor);
    bool nonshared_stat = minor <= 32;
    bool old_init_fini = minor <= 33;
    std::string start_directory = platform.arch == "x86_64" ? "x86_64" : "aarch64";

    std::vector<std::string> includes = glibc_include_flags(platform);

    std::vector<std::string> start_flags = common_flags(platform, true);
    start_flags.insert(start_flags.end(), includes.begin(), includes.end());
    for (const char *flag : {"-w", "-D_LIBC_REENTRANT", "-include"}) {
        start_flags.push_back(flag);
    }
    start_flags.push_back(glibc + "/include/libc-modules.h");
    start_flags.push_back("-DMODULE_NAME=libc");
    start_flags.push_back("-include");
    start_flags.push_back(glibc + "/include/libc-symbols.h");
    for (const char *flag : {"-DPIC", "-DSHARED", "-DTOP_NAMESPACE=glibc", "-DASSEMBLER", "-Wa,--noexecstack"}) {
        start_flags.push_back(flag);
    }

    std::vector<std::string> note_flags = common_flags(platform, true);
    note_flags.push_back("-I");
    note_flags.push_back(glibc + "/csu");
    note_flags.insert(note_flags.end(), includes.begin(), includes.end());
    for (const char *flag : {"-w", "-D_LIBC_REENTRANT", "-DMODULE_NAME=libc", "-DTOP_NAMESPACE=glibc", "-DASSEMBLER", "-Wa,--noexecstack"}) {
        note_flags.push_back(flag);
    }

    std::vector<std::string> init_flags = common_flags(platform, true);
    init_flags.push_back("-w");

    std::vector<Compile> crt = {
        {glibc + "/sysdeps/" + start_directory + "/" + (old_init_fini ? "start-2.33.S" : "start.S"), work + "/start.o", start_flags},
        {glibc + "/csu/abi-note.S", work + "/abi-note.o", note_flags},
        {glibc + "/csu/init.c", work + "/init.o", init_flags},
    };
    compile_all(target, crt);
    for (const char *name : {"crt1.o", "Scrt1.o"}) {
        fs::remove(out + "/" + name);
        run_checked({options.tonic, "ld.lld", "-r", "-o", out + "/" + name, crt[0].object, crt[1].object, crt[2].object});
    }

    std::vector<std::string> shared = {"stdlib/atexit.c", "stdlib/at_quick_exit.c", "sysdeps/pthread/pthread_atfork.c", "debug/stack_chk_fail_local.c"};
    if (nonshared_stat) {
        for (const char *name : {"stat", "fstat", "lstat", "stat64", "fstat64", "lstat64", "fstatat", "fstatat64", "mknodat", "mknod"}) {
            shared.push_back(std::string("io/") + name + "-2.32.c");
        }
    }
    if (old_init_fini) {
        shared.push_back("csu/elf-init-2.33.c");
    }
    std::vector<Compile> nonshared;
    std::set<std::string> used;
    for (const std::string &source : shared) {
        std::vector<std::string> flags = common_flags(platform, true);
        for (const char *flag : {"-w", "-std=gnu11", "-fgnu89-inline", "-fmerge-all-constants", "-frounding-math", "-fno-common", "-fmath-errno", "-ftls-model=initial-exec", "-Qunused-arguments"}) {
            flags.push_back(flag);
        }
        flags.insert(flags.end(), includes.begin(), includes.end());
        flags.push_back("-DNO_INITFINI");
        flags.push_back("-D_LIBC_REENTRANT");
        flags.push_back("-include");
        flags.push_back(glibc + "/include/libc-modules.h");
        flags.push_back("-DMODULE_NAME=libc");
        flags.push_back("-include");
        flags.push_back(glibc + "/include/libc-symbols.h");
        flags.push_back("-DPIC");
        flags.push_back("-DLIBC_NONSHARED=1");
        flags.push_back("-DTOP_NAMESPACE=glibc");
        std::string object = work + "/" + object_name(source, used);
        nonshared.push_back({glibc + "/" + source, object, flags});
    }
    compile_all(target, nonshared);
    make_archive(out + "/libc_nonshared.a", nonshared);
}

void build_glibc(const Platform &platform) {
    build_glibc_variant(platform, "glibc-2.32", 32);
    build_glibc_variant(platform, "glibc-2.33", 33);
    build_glibc_variant(platform, "glibc-2.34", 34);
}

std::vector<std::string> mingw_flags(const Platform &platform, bool runtime) {
    std::vector<std::string> flags = common_flags(platform, false, !runtime);
    std::vector<std::string> base = {"-w", "-std=gnu11", "-D__USE_MINGW_ANSI_STDIO=0", "-isystem", libc_path("include/any-windows-any")};
    flags.insert(flags.end(), base.begin(), base.end());
    if (runtime) {
        std::vector<std::string> more = {"-D__MSVCRT_VERSION__=0x700", "-D_CRTBLD", "-D_SYSCRT=1", "-D_WIN32_WINNT=0x0f00", "-DCRTDLL=1", "-DHAVE_CONFIG_H", "-I", libc_path("mingw/include")};
        flags.insert(flags.end(), more.begin(), more.end());
    }
    return flags;
}

void build_mingw(const Platform &platform) {
    std::string out = options.out + "/" + options.target;
    fs::create_directories(out);
    std::string work = work_directory("mingw");
    std::string target = options.target;

    std::vector<Compile> crt2 = {{libc_path("mingw/crt/crtexe.c"), out + "/crt2.o", mingw_flags(platform, true)}};
    crt2[0].flags = common_flags(platform, false, false);
    {
        std::vector<std::string> flags = mingw_flags(platform, true);
        flags.erase(std::remove(flags.begin(), flags.end(), "-ffunction-sections"), flags.end());
        flags.push_back("-fno-function-sections");
        crt2[0].flags = flags;
    }
    compile_all(target, crt2);
    std::vector<Compile> dllcrt2 = {{libc_path("mingw/crt/crtdll.c"), out + "/dllcrt2.o", mingw_flags(platform, true)}};
    compile_all(target, dllcrt2);

    std::vector<std::string> sources = read_list("mingw-generic-sources.txt");
    std::vector<std::string> arch = read_list(platform.arch == "x86_64" ? "mingw-x86-sources.txt" : "mingw-arm-sources.txt");
    sources.insert(sources.end(), arch.begin(), arch.end());

    std::vector<Compile> compiles;
    std::set<std::string> used;
    std::string objects = work + "/objects";
    fs::create_directories(objects);
    for (const std::string &source : sources) {
        compiles.push_back({libc_path("mingw/" + source), objects + "/" + object_name(source, used), mingw_flags(platform, true)});
    }
    for (const std::string &source : read_list("mingw-winpthreads-sources.txt")) {
        std::vector<std::string> flags = mingw_flags(platform, false);
        flags.push_back("-DIN_WINPTHREAD");
        compiles.push_back({libc_path("mingw/" + source), objects + "/" + object_name(source, used), flags});
    }
    compile_all(target, compiles);
    make_archive(out + "/libmingw32.a", compiles);
}

void build_unwind(const Platform &platform) {
    std::string out = options.out + "/" + options.target;
    fs::create_directories(out);
    std::string work = work_directory("unwind");
    std::string unwind = options.llvmSource + "/libunwind";
    std::vector<Compile> compiles;
    std::set<std::string> used;
    for (const char *name : {"libunwind.cpp", "Unwind-EHABI.cpp", "Unwind-seh.cpp", "UnwindLevel1.c", "UnwindLevel1-gcc-ext.c", "Unwind-sjlj.c", "Unwind-wasm.c", "UnwindRegistersRestore.S", "UnwindRegistersSave.S"}) {
        std::string source = unwind + "/src/" + name;
        std::vector<std::string> flags = common_flags(platform, false);
        if (ends_with(source, ".c")) {
            flags.push_back("-std=c99");
            flags.push_back("-fexceptions");
        } else if (ends_with(source, ".cpp")) {
            flags.push_back("-fno-exceptions");
            flags.push_back("-fno-rtti");
        }
        for (const char *flag : {"-w", "-I", "-D_LIBUNWIND_HIDE_SYMBOLS", "-Wa,--noexecstack", "-fvisibility=hidden", "-fvisibility-inlines-hidden", "-fvisibility-global-new-delete=force-hidden", "-D_LIBUNWIND_IS_NATIVE_ONLY", "-nostdinc++"}) {
            if (std::string(flag) == "-I") {
                flags.push_back("-I");
                flags.push_back(unwind + "/include");
            } else {
                flags.push_back(flag);
            }
        }
        compiles.push_back({source, work + "/" + object_name(source, used), flags});
    }
    compile_all(options.target, compiles);
    make_archive(out + "/libunwind.a", compiles);
}

std::vector<std::string> cxx_flags(const Platform &platform) {
    std::vector<std::string> flags = common_flags(platform, true);
    flags.push_back("-O3");
    for (const char *flag : {"-D_LIBCPP_ABI_VERSION=1", "-D_LIBCPP_ABI_NAMESPACE=__1", "-D_LIBCPP_HAS_THREADS=1", "-D_LIBCPP_HAS_MONOTONIC_CLOCK", "-D_LIBCPP_HAS_TERMINAL", "-D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS", "-D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS", "-D_LIBCPP_HAS_VENDOR_AVAILABILITY_ANNOTATIONS=0", "-D_LIBCPP_HAS_FILESYSTEM", "-D_LIBCPP_HAS_RANDOM_DEVICE", "-D_LIBCPP_HAS_LOCALIZATION", "-D_LIBCPP_HAS_UNICODE", "-D_LIBCPP_HAS_WIDE_CHARACTERS", "-D_LIBCPP_HAS_NO_STD_MODULES", "-D_LIBCPP_PSTL_BACKEND_SERIAL", "-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_NONE", "-D_LIBCPP_ASSERTION_SEMANTIC_DEFAULT=_LIBCPP_ASSERTION_SEMANTIC_IGNORE", "-w", "-DNDEBUG", "-D_LIBCPP_BUILDING_LIBRARY", "-fvisibility=hidden", "-fvisibility-inlines-hidden", "-nostdinc++", "-std=c++26"}) {
        flags.push_back(flag);
    }
    flags.push_back(platform.abi == "musl" ? "-D_LIBCPP_HAS_MUSL_LIBC=1" : "-D_LIBCPP_HAS_MUSL_LIBC=0");
    if (platform.os == "linux") {
        flags.push_back("-D_LIBCPP_HAS_TIME_ZONE_DATABASE");
    }
    std::string cxx = options.llvmSource + "/libcxx";
    std::string cxxabi = options.llvmSource + "/libcxxabi";
    for (const std::string &directory : {cxx + "/include", cxxabi + "/include", cxx + "/src"}) {
        flags.push_back("-I");
        flags.push_back(directory);
    }
    return flags;
}

void build_cxx(const Platform &platform) {
    std::string out = options.out + "/" + options.target;
    fs::create_directories(out);
    std::string work = work_directory("cxx");
    std::vector<Compile> library;
    std::vector<Compile> abi;
    std::set<std::string> used;
    for (const std::string &name : read_list("libcxx-sources.txt")) {
        if (starts_with(name, "src/support/win32/") && platform.os != "windows") {
            continue;
        }
        std::string source = options.llvmSource + "/libcxx/" + name;
        std::vector<std::string> flags = cxx_flags(platform);
        for (const char *flag : {"-DLIBC_NAMESPACE=__llvm_libc_common_utils", "-DLIBCXX_BUILDING_LIBCXXABI", "-D_LIBCPP_HAS_NO_PRAGMA_SYSTEM_HEADER", "-faligned-allocation", "-I"}) {
            flags.push_back(flag);
        }
        flags.push_back(options.llvmSource + "/libc");
        library.push_back({source, work + "/" + object_name(source, used), flags});
    }
    for (const std::string &name : read_list("libcxxabi-sources.txt")) {
        if (name == "src/cxa_noexception.cpp") {
            continue;
        }
        std::string source = options.llvmSource + "/libcxxabi/" + name;
        std::vector<std::string> flags = cxx_flags(platform);
        for (const char *flag : {"-D_LIBCXXABI_BUILDING_LIBRARY", "-fstrict-aliasing", "-funwind-tables"}) {
            flags.push_back(flag);
        }
        if (platform.abi == "gnu" && platform.os == "linux") {
            flags.push_back("-DHAVE___CXA_THREAD_ATEXIT_IMPL");
        }
        abi.push_back({source, work + "/" + object_name(source, used), flags});
    }
    std::vector<Compile> all = library;
    all.insert(all.end(), abi.begin(), abi.end());
    compile_all(options.target, all);
    make_archive(out + "/libc++.a", library);
    make_archive(out + "/libc++abi.a", abi);
}

std::vector<std::string> ubsan_flags(const Platform &platform) {
    std::vector<std::string> flags = common_flags(platform, true);
    for (const char *flag : {"-std=c++17", "-fno-rtti", "-fno-exceptions", "-fno-builtin", "-funwind-tables", "-fvisibility=hidden", "-fno-lto", "-w", "-DNDEBUG", "-DHAVE_RPC_XDR_H=0", "-nostdinc++"}) {
        flags.push_back(flag);
    }
    flags.push_back("-DSANITIZER_SUPPORTS_WEAK_HOOKS=0");
    if (platform.os == "windows") {
        flags.push_back("-fms-extensions");
    }
    flags.push_back("-I");
    flags.push_back(options.llvmSource + "/compiler-rt/lib");
    return flags;
}

void build_ubsan(const Platform &platform) {
    std::string out = options.out + "/" + options.target;
    fs::create_directories(out);
    std::string work = work_directory("ubsan");
    std::string lib = options.llvmSource + "/compiler-rt/lib/";
    std::vector<Compile> standalone;
    std::vector<Compile> cxx;
    std::set<std::string> used;
    for (const std::string &name : read_list("ubsan-sources.txt")) {
        standalone.push_back({lib + name, work + "/" + object_name(name, used), ubsan_flags(platform)});
    }
    for (const std::string &name : read_list("ubsan-cxx-sources.txt")) {
        std::vector<std::string> flags = cxx_flags(platform);
        flags.push_back("-DHAVE_RPC_XDR_H=0");
        flags.push_back("-funwind-tables");
        flags.push_back("-I");
        flags.push_back(lib);
        if (platform.os == "windows") {
            flags.push_back("-fms-extensions");
        }
        cxx.push_back({lib + name, work + "/" + object_name(name, used), flags});
    }
    std::vector<Compile> all = standalone;
    all.insert(all.end(), cxx.begin(), cxx.end());
    compile_all(options.target, all);
    make_archive(out + "/libclang_rt.ubsan_standalone.a", standalone);
    make_archive(out + "/libclang_rt.ubsan_standalone_cxx.a", cxx);
}

void write_wrapper(const std::string &path, const std::string &body) {
    write_file(path, "#!/bin/sh\n" + body);
    fs::permissions(path, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec);
}

void build_builtins(const Platform &platform, const std::string &llvm_install) {
    std::string out = options.out + "/" + options.target;
    fs::create_directories(out);
    std::string work = work_directory("builtins");
    std::string compile_target = platform.os == "linux" && platform.abi == "none" ? platform.arch + "-linux-musl" : piece_target(options.target);
    std::string wrappers = work + "/wrappers";
    fs::create_directories(wrappers);
    write_wrapper(wrappers + "/cc.sh",
        "set -eu\n"
        "arguments=\"\"\n"
        "skip=0\n"
        "for argument in \"$@\"; do\n"
        "    if [ \"$skip\" = 1 ]; then skip=0; continue; fi\n"
        "    case \"$argument\" in\n"
        "        --target=*) ;;\n"
        "        -target) skip=1 ;;\n"
        "        *) arguments=\"$arguments '$argument'\" ;;\n"
        "    esac\n"
        "done\n"
        "eval exec \"" + options.tonic + "\" cc -target " + compile_target + " -ffile-prefix-map=" + options.llvmSource + "=llvm-project $arguments\n");
    write_wrapper(wrappers + "/ar.sh", "exec \"" + options.tonic + "\" ar \"$@\"\n");
    write_wrapper(wrappers + "/ranlib.sh", "exec \"" + options.tonic + "\" ranlib \"$@\"\n");

    std::string system_name = platform.os == "linux" ? "Linux" : platform.os == "windows" ? "Windows" : "Generic";
    std::string processor = platform.arch == "x86_64" ? "x86_64" : platform.arch == "aarch64" ? "aarch64" : platform.arch;
    std::string triple_os = platform.os == "linux" ? "linux" : platform.os == "windows" ? "windows-gnu" : platform.os == "macos" ? "darwin" : "none";
    std::string compiler_triple = (platform.arch == "wasm32" || platform.arch == "wasm64") ? platform.arch + "-unknown-unknown" : platform.arch + "-unknown-" + triple_os;

    std::string build = work + "/build";
    fs::create_directories(build);
    std::vector<std::string> configure = {
        options.cmake, "-S", options.llvmSource + "/compiler-rt/lib/builtins", "-B", build, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_SYSTEM_NAME=" + system_name,
        "-DCMAKE_SYSTEM_PROCESSOR=" + processor,
        "-DCMAKE_C_COMPILER=" + wrappers + "/cc.sh",
        "-DCMAKE_ASM_COMPILER=" + wrappers + "/cc.sh",
        "-DCMAKE_CXX_COMPILER=" + wrappers + "/cc.sh",
        "-DCMAKE_AR=" + wrappers + "/ar.sh",
        "-DCMAKE_RANLIB=" + wrappers + "/ranlib.sh",
        "-DCMAKE_OBJDUMP=" + llvm_install + "/bin/llvm-objdump",
        "-DCMAKE_C_COMPILER_WORKS=ON",
        "-DCMAKE_CXX_COMPILER_WORKS=ON",
        "-DCMAKE_ASM_COMPILER_WORKS=ON",
        "-DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON",
        "-DCMAKE_C_COMPILER_TARGET=" + compiler_triple,
        "-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY",
        "-DCOMPILER_RT_OS_DIR=.",
        "-DLLVM_CMAKE_DIR=" + llvm_install + "/lib/cmake/llvm",
    };
    if (platform.os == "freestanding" || platform.abi == "none") {
        configure.push_back("-DCOMPILER_RT_BAREMETAL_BUILD=ON");
    }
    run_checked(configure);
    run_checked({options.cmake, "--build", build, "-j", std::to_string(options.jobs)});
    std::string produced;
    for (const fs::directory_entry &entry : fs::recursive_directory_iterator(build)) {
        std::string name = entry.path().filename().string();
        if (starts_with(name, "libclang_rt.builtins") && ends_with(name, ".a")) {
            produced = entry.path().string();
        }
    }
    if (produced.empty()) {
        fatal("the builtins build produced no archive");
    }
    fs::copy_file(produced, out + "/libcompiler_rt.a", fs::copy_options::overwrite_existing);
}

}

int main(int argc, char **argv) {
    std::string llvm_install;
    bool only_builtins = false;
    bool only_cxx = false;
    bool only_ubsan = false;
    for (int index = 1; index < argc; index++) {
        std::string argument = argv[index];
        if (argument == "--tonic") {
            options.tonic = flag_value(argument, argc, argv, index);
        } else if (argument == "--repo") {
            options.repo = flag_value(argument, argc, argv, index);
        } else if (argument == "--llvm-source") {
            options.llvmSource = flag_value(argument, argc, argv, index);
        } else if (argument == "--llvm-install") {
            llvm_install = flag_value(argument, argc, argv, index);
        } else if (argument == "--target") {
            options.target = flag_value(argument, argc, argv, index);
        } else if (argument == "--out") {
            options.out = flag_value(argument, argc, argv, index);
        } else if (argument == "--scratch") {
            options.scratch = flag_value(argument, argc, argv, index);
        } else if (argument == "--cmake") {
            options.cmake = flag_value(argument, argc, argv, index);
        } else if (argument == "--jobs") {
            options.jobs = atoi(flag_value(argument, argc, argv, index).c_str());
        } else if (argument == "--builtins-only") {
            only_builtins = true;
        } else if (argument == "--cxx-only") {
            only_cxx = true;
        } else if (argument == "--ubsan-only") {
            only_ubsan = true;
        } else {
            fatal("unknown argument " + argument);
        }
    }
    if (options.tonic.empty() || options.repo.empty() || options.llvmSource.empty() || options.target.empty() || options.out.empty() || options.scratch.empty() || llvm_install.empty()) {
        fatal("usage: build_pieces --tonic <tonic> --repo <tonic repo> --llvm-source <llvm-project> --llvm-install <llvm install> --target <target> --out <lib directory> --scratch <directory> [--jobs N] [--cmake path] [--builtins-only] [--cxx-only] [--ubsan-only]");
    }
    Platform platform = parse_platform(options.target);
    bool with_libc = platform.os == "linux" && (platform.abi == "musl" || platform.abi == "gnu");
    bool with_cxx = with_libc || platform.os == "windows" || platform.os == "macos";
    if (only_cxx) {
        if (!with_cxx) {
            fatal("no C++ library for " + options.target);
        }
        build_cxx(platform);
        return 0;
    }
    if (only_ubsan) {
        if (!with_cxx) {
            fatal("no UBSan runtime for " + options.target);
        }
        build_ubsan(platform);
        return 0;
    }
    if (!only_builtins) {
        if (platform.os == "linux" && platform.abi == "musl") {
            build_musl(platform);
        } else if (platform.os == "linux" && platform.abi == "gnu") {
            build_glibc(platform);
        } else if (platform.os == "windows") {
            build_mingw(platform);
        }
        if (with_libc || platform.os == "windows") {
            build_unwind(platform);
        }
        if (with_cxx) {
            build_cxx(platform);
            build_ubsan(platform);
        }
    }
    build_builtins(platform, llvm_install);
    return 0;
}
