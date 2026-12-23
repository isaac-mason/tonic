#include "tool_support.h"

#include <map>
#include <set>

using namespace tool;

struct LibcTarget {
    const char *directory;
    const char *destination;
};

static const LibcTarget glibc_targets[] = {
    {"arc-linux-gnu", "arc-linux-gnu"},
    {"arm-linux-gnueabihf", "arm-linux-gnu"},
    {"arm-linux-gnueabi", "arm-linux-gnu"},
    {"aarch64-linux-gnu", "aarch64-linux-gnu"},
    {"aarch64_be-linux-gnu", "aarch64-linux-gnu"},
    {"csky-linux-gnuabiv2", "csky-linux-gnu"},
    {"loongarch32-linux-gnuf64", "loongarch-linux-gnu"},
    {"loongarch32-linux-gnusf", "loongarch-linux-gnu"},
    {"loongarch64-linux-gnuf64", "loongarch-linux-gnu"},
    {"loongarch64-linux-gnusf", "loongarch-linux-gnu"},
    {"m68k-linux-gnu", "m68k-linux-gnu"},
    {"mips-linux-gnu", "mips-linux-gnu"},
    {"mips-linux-gnu-soft", "mips-linux-gnu"},
    {"mips-linux-gnu-nan2008", "mips-linux-gnu"},
    {"mips-linux-gnu-nan2008-soft", "mips-linux-gnu"},
    {"mips64-linux-gnu-n64", "mips-linux-gnu"},
    {"mips64-linux-gnu-n32", "mips-linux-gnu"},
    {"mips64-linux-gnu-n32-soft", "mips-linux-gnu"},
    {"mips64-linux-gnu-n64-soft", "mips-linux-gnu"},
    {"mips64-linux-gnu-n64-nan2008", "mips-linux-gnu"},
    {"mips64-linux-gnu-n32-nan2008", "mips-linux-gnu"},
    {"mips64-linux-gnu-n32-nan2008-soft", "mips-linux-gnu"},
    {"mips64-linux-gnu-n64-nan2008-soft", "mips-linux-gnu"},
    {"powerpc64le-linux-gnu", "powerpc-linux-gnu"},
    {"riscv32-linux-gnu-rv32imafdc-ilp32d", "riscv-linux-gnu"},
    {"riscv32-linux-gnu-rv32imac-ilp32", "riscv-linux-gnu"},
    {"riscv64-linux-gnu-rv64imafdc-lp64d", "riscv-linux-gnu"},
    {"riscv64-linux-gnu-rv64imac-lp64", "riscv-linux-gnu"},
    {"s390x-linux-gnu", "s390x-linux-gnu"},
    {"sparcv9-linux-gnu", "sparc-linux-gnu"},
    {"sparc64-linux-gnu", "sparc-linux-gnu"},
    {"i686-linux-gnu", "x86-linux-gnu"},
    {"x86_64-linux-gnu", "x86-linux-gnu"},
    {"x86_64-linux-gnu-x32", "x86-linux-gnu"},
};

static const LibcTarget musl_targets[] = {
    {"arm", "arm-linux-musl"},
    {"aarch64", "aarch64-linux-musl"},
    {"hexagon", "hexagon-linux-musl"},
    {"loongarch64", "loongarch64-linux-musl"},
    {"m68k", "m68k-linux-musl"},
    {"mips", "mips-linux-musl"},
    {"mips64", "mips64-linux-musl"},
    {"mipsn32", "mips64-linux-musln32"},
    {"powerpc", "powerpc-linux-musl"},
    {"powerpc64", "powerpc64-linux-musl"},
    {"riscv32", "riscv32-linux-musl"},
    {"riscv64", "riscv64-linux-musl"},
    {"s390x", "s390x-linux-musl"},
    {"i386", "x86-linux-musl"},
    {"x86_64", "x86_64-linux-musl"},
    {"x32", "x86_64-linux-muslx32"},
};

static const LibcTarget freebsd_targets[] = {
    {"armv7", "arm-freebsd-none"},
    {"aarch64", "aarch64-freebsd-none"},
    {"powerpc64", "powerpc64-freebsd-none"},
    {"riscv64", "riscv64-freebsd-none"},
    {"amd64", "x86_64-freebsd-none"},
};

static const LibcTarget netbsd_targets[] = {
    {"evbarmv7hf", "arm-netbsd-none"},
    {"evbarm64", "aarch64-netbsd-none"},
    {"mac68k", "m68k-netbsd-none"},
    {"evbmips", "mips-netbsd-none"},
    {"evbppc", "powerpc-netbsd-none"},
    {"riscv32", "riscv32-netbsd-none"},
    {"riscv64", "riscv64-netbsd-none"},
    {"sparc", "sparc-netbsd-none"},
    {"sparc64", "sparc64-netbsd-none"},
    {"i386", "x86-netbsd-none"},
    {"amd64", "x86_64-netbsd-none"},
};

static const LibcTarget openbsd_targets[] = {
    {"armv7", "arm-openbsd-none"},
    {"arm64", "aarch64-openbsd-none"},
    {"octeon", "mips64-openbsd-none"},
    {"macppc", "powerpc-openbsd-none"},
    {"powerpc64", "powerpc64-openbsd-none"},
    {"riscv64", "riscv64-openbsd-none"},
    {"sparc64", "sparc64-openbsd-none"},
    {"i386", "x86-openbsd-none"},
    {"amd64", "x86_64-openbsd-none"},
};

struct Libc {
    const char *name;
    const LibcTarget *targets;
    size_t target_count;
};

#define LIBC(name) {#name, name##_targets, sizeof(name##_targets) / sizeof(name##_targets[0])}

static const Libc libcs[] = {LIBC(glibc), LIBC(musl), LIBC(freebsd), LIBC(netbsd), LIBC(openbsd)};

struct Contents {
    std::string bytes;
    size_t hit_count = 0;
    bool is_generic = false;
};

static std::string trim_whitespace(const std::string &text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\r' || text[begin] == '\n' || text[begin] == '\t')) begin++;
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\r' || text[end - 1] == '\n' || text[end - 1] == '\t')) end--;
    return text.substr(begin, end - begin);
}

static void usage(const char *program) {
    std::fprintf(stderr, "Usage: %s [--search-path <dir>] --out <dir> --abi <name>\n", program);
    std::fprintf(stderr, "--search-path can be used any number of times.\n");
    std::fprintf(stderr, "    subdirectories of search paths look like, e.g. x86_64-linux-gnu\n");
    std::fprintf(stderr, "--out is a dir that will be created, and populated with the results\n");
    std::fprintf(stderr, "--abi is either glibc, musl, freebsd, netbsd or openbsd\n");
    std::exit(1);
}

int main(int argc, char **argv) {
    std::vector<std::string> search_paths;
    std::string out_dir;
    std::string abi_name;
    for (int i = 1; i < argc; i++) {
        std::string argument = argv[i];
        if (argument == "--help") usage(argv[0]);
        if (i + 1 >= argc) {
            std::fprintf(stderr, "expected argument after '%s'\n", argv[i]);
            usage(argv[0]);
        }
        if (argument == "--search-path") {
            search_paths.push_back(argv[++i]);
        } else if (argument == "--out") {
            out_dir = argv[++i];
        } else if (argument == "--abi") {
            abi_name = argv[++i];
        } else {
            std::fprintf(stderr, "unrecognized argument: %s\n", argv[i]);
            usage(argv[0]);
        }
    }
    if (out_dir.empty() || abi_name.empty()) usage(argv[0]);
    const Libc *libc = std::find_if(std::begin(libcs), std::end(libcs), [&](const Libc &item) { return abi_name == item.name; });
    if (libc == std::end(libcs)) {
        std::fprintf(stderr, "unrecognized C ABI: %s\n", abi_name.c_str());
        usage(argv[0]);
    }
    bool is_glibc = abi_name == "glibc";
    bool is_musl = abi_name == "musl";
    std::string generic_name = "generic-" + abi_name;

    const LibcTarget *targets = libc->targets;
    size_t target_count = libc->target_count;

    std::map<std::string, Contents> hash_to_contents;
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> path_table;
    size_t max_bytes_saved = 0;
    size_t total_bytes = 0;

    for (size_t t = 0; t < target_count; t++) {
        const LibcTarget &target = targets[t];
        bool unified = is_glibc && std::string(target.directory) != target.destination;
        bool found = false;
        for (const std::string &search_path : search_paths) {
            fs::path include_dir = is_musl ? fs::path(search_path) / target.directory / "usr" / "local" / "musl" / "include"
                                           : fs::path(search_path) / target.directory / "usr" / "include";
            if (!fs::is_directory(include_dir)) continue;
            found = true;
            for (const fs::directory_entry &entry : fs::recursive_directory_iterator(include_dir)) {
                if (!entry.is_regular_file() && !entry.is_symlink()) continue;
                std::string relative = fs::relative(entry.path(), include_dir).generic_string();
                std::string raw;
                if (!entry.is_regular_file() || !read_file(entry.path(), raw)) fatal("unable to read '" + entry.path().string() + "'");
                std::string trimmed = trim_whitespace(raw);
                total_bytes += raw.size();
                std::string key = relative;
                key.push_back('\0');
                key += trimmed;
                auto inserted = hash_to_contents.emplace(key, Contents());
                if (!inserted.second) {
                    max_bytes_saved += raw.size();
                    inserted.first->second.hit_count++;
                    std::fprintf(stderr, "duplicate: %s %s (%zu)\n", target.directory, relative.c_str(), raw.size());
                } else {
                    inserted.first->second.bytes = trimmed;
                    inserted.first->second.hit_count = 1;
                }
                std::vector<std::pair<std::string, std::string>> &target_to_hash = path_table[relative];
                auto existing = std::find_if(target_to_hash.begin(), target_to_hash.end(), [&](const std::pair<std::string, std::string> &item) { return item.first == target.destination; });
                if (unified) {
                    if (existing != target_to_hash.end()) {
                        std::fprintf(stderr, "overwrote: %s %s %s\n", target.directory, relative.c_str(), target.destination);
                    } else {
                        target_to_hash.emplace_back(target.destination, key);
                    }
                } else {
                    if (existing != target_to_hash.end()) {
                        fatal("duplicate destination " + std::string(target.destination) + " for " + relative);
                    }
                    target_to_hash.emplace_back(target.destination, key);
                }
            }
            break;
        }
        if (!found) {
            std::fprintf(stderr, "warning: libc target not found: %s\n", target.directory);
        }
    }
    std::fprintf(stderr, "summary: %zu could be reduced to %zu\n", total_bytes, total_bytes - max_bytes_saved);
    fs::create_directories(out_dir);

    for (auto &path_entry : path_table) {
        std::vector<Contents *> contents_list;
        for (auto &target_entry : path_entry.second) {
            contents_list.push_back(&hash_to_contents[target_entry.second]);
        }
        std::stable_sort(contents_list.begin(), contents_list.end(), [](const Contents *a, const Contents *b) { return a->hit_count < b->hit_count; });
        Contents *best = contents_list.back();
        contents_list.pop_back();
        if (best->hit_count > 1) {
            write_file(fs::path(out_dir) / generic_name / path_entry.first, best->bytes);
            best->is_generic = true;
            while (!contents_list.empty()) {
                Contents *contender = contents_list.back();
                contents_list.pop_back();
                if (contender->hit_count > 1) {
                    std::fprintf(stderr, "Missed opportunity (%zu): %s\n", contender->hit_count * contender->bytes.size(), path_entry.first.c_str());
                } else {
                    break;
                }
            }
        }
        for (auto &target_entry : path_entry.second) {
            const Contents &contents = hash_to_contents[target_entry.second];
            if (contents.is_generic) continue;
            write_file(fs::path(out_dir) / target_entry.first / path_entry.first, contents.bytes);
        }
    }
    return 0;
}
