#include "tool_support.h"

#include <map>

using namespace tool;

struct LinuxTarget {
    const char *name;
    const char *architecture;
};

static const LinuxTarget linux_targets[] = {
    {"arc", "arc"},
    {"arm", "arm"},
    {"arm64", "aarch64"},
    {"csky", "csky"},
    {"hexagon", "hexagon"},
    {"m68k", "m68k"},
    {"loongarch", "loongarch"},
    {"mips", "mips"},
    {"powerpc", "powerpc"},
    {"riscv", "riscv"},
    {"s390", "s390x"},
    {"sparc", "sparc"},
    {"x86", "x86"},
    {"xtensa", "xtensa"},
};

static const char *const bad_files[] = {
    "any-linux-any/linux/netfilter/xt_CONNMARK.h",
    "any-linux-any/linux/netfilter/xt_DSCP.h",
    "any-linux-any/linux/netfilter/xt_MARK.h",
    "any-linux-any/linux/netfilter/xt_RATEEST.h",
    "any-linux-any/linux/netfilter/xt_TCPMSS.h",
    "any-linux-any/linux/netfilter_ipv4/ipt_ECN.h",
    "any-linux-any/linux/netfilter_ipv4/ipt_TTL.h",
    "any-linux-any/linux/netfilter_ipv6/ip6t_HL.h",
};

struct Contents {
    std::string bytes;
    size_t hit_count = 0;
    bool is_generic = false;
};

struct TargetHash {
    std::string architecture;
    std::string key;
};

static void usage_and_exit(const char *argv0) {
    std::fprintf(stderr, "Usage: %s [--search-path <dir>] --out <dir>\n", argv0);
    std::fprintf(stderr, "--search-path can be used any number of times.\n");
    std::fprintf(stderr, "    subdirectories of search paths look like, e.g. arm64/include\n");
    std::fprintf(stderr, "--out is a dir that will be created, and populated with the results\n");
    std::exit(1);
}

int main(int argc, char **argv) {
    std::vector<fs::path> search_paths;
    fs::path out_dir;

    for (int i = 1; i < argc; i += 2) {
        std::string argument = argv[i];
        if (argument == "--help") usage_and_exit(argv[0]);
        if (i + 1 >= argc) {
            std::fprintf(stderr, "expected argument after '%s'\n", argument.c_str());
            usage_and_exit(argv[0]);
        }
        if (argument == "--search-path") {
            search_paths.push_back(argv[i + 1]);
        } else if (argument == "--out") {
            out_dir = argv[i + 1];
        } else {
            std::fprintf(stderr, "unrecognized argument: %s\n", argument.c_str());
            usage_and_exit(argv[0]);
        }
    }
    if (out_dir.empty()) usage_and_exit(argv[0]);

    const std::string generic_name = "any-linux-any";

    std::vector<std::string> path_order;
    std::map<std::string, std::vector<TargetHash>> path_table;
    std::map<std::string, Contents> hash_to_contents;
    size_t max_bytes_saved = 0;
    size_t total_bytes = 0;

    for (const LinuxTarget &linux_target : linux_targets) {
        bool found = false;
        for (const fs::path &search_path : search_paths) {
            fs::path target_include_dir = search_path / linux_target.name / "include";
            if (!fs::is_directory(target_include_dir)) continue;
            found = true;

            for (const fs::path &relative : list_files(target_include_dir)) {
                std::string rel_path = relative.generic_string();
                std::string raw_bytes;
                if (!read_file(target_include_dir / relative, raw_bytes))
                    fatal("unable to read '" + (target_include_dir / relative).string() + "'");
                std::string trimmed = trim(raw_bytes);
                total_bytes += raw_bytes.size();

                std::string key = rel_path;
                key.push_back('\0');
                key += trimmed;

                auto inserted = hash_to_contents.try_emplace(key);
                Contents &contents = inserted.first->second;
                if (!inserted.second) {
                    max_bytes_saved += raw_bytes.size();
                    contents.hit_count += 1;
                    std::fprintf(stderr, "duplicate: %s %s (%zu)\n", linux_target.name, rel_path.c_str(), raw_bytes.size());
                } else {
                    contents.bytes = trimmed;
                    contents.hit_count = 1;
                }

                auto path_inserted = path_table.try_emplace(rel_path);
                if (path_inserted.second) path_order.push_back(rel_path);
                path_inserted.first->second.push_back({linux_target.architecture, key});
            }
            break;
        }
        if (!found) std::fprintf(stderr, "warning: libc target not found: %s\n", linux_target.name);
    }
    std::fprintf(stderr, "summary: %zu could be reduced to %zu\n", total_bytes, total_bytes - max_bytes_saved);

    std::error_code error;
    fs::create_directories(out_dir, error);

    for (const std::string &rel_path : path_order) {
        std::vector<TargetHash> &targets = path_table[rel_path];
        std::vector<Contents *> contents_list;
        for (const TargetHash &target : targets) contents_list.push_back(&hash_to_contents[target.key]);
        std::stable_sort(contents_list.begin(), contents_list.end(),
                         [](const Contents *a, const Contents *b) { return a->hit_count < b->hit_count; });

        Contents *best_contents = contents_list.back();
        contents_list.pop_back();
        if (best_contents->hit_count > 1) {
            write_file(out_dir / generic_name / rel_path, best_contents->bytes);
            best_contents->is_generic = true;
            while (!contents_list.empty()) {
                Contents *contender = contents_list.back();
                contents_list.pop_back();
                if (contender->hit_count > 1) {
                    size_t missed = contender->hit_count * contender->bytes.size();
                    std::fprintf(stderr, "Missed opportunity (%zu): %s\n", missed, rel_path.c_str());
                } else {
                    break;
                }
            }
        }
        for (const TargetHash &target : targets) {
            const Contents &contents = hash_to_contents[target.key];
            if (contents.is_generic) continue;
            write_file(out_dir / (target.architecture + "-linux-any") / rel_path, contents.bytes);
        }
    }

    for (const char *bad_file : bad_files) fs::remove(out_dir / bad_file, error);
    return 0;
}
