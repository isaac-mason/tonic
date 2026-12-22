#include "tool_support.h"

#include "../src/glibc_symbols.h"

#include <cstdint>
#include <map>
#include <set>
#include <utility>

using namespace tool;

using Definitions = std::map<std::string, std::map<std::string, bool>>;

struct Release {
    std::string name;
    size_t target;
    unsigned version;
    std::map<unsigned, Definitions> libraries;
    std::vector<GlibcSymbol> listed;
};

struct Elf {
    const std::string &data;
    std::string path;

    uint64_t read(uint64_t offset, unsigned size) const {
        if (offset + size > data.size()) fatal("truncated library '" + path + "'");
        uint64_t value = 0;
        for (unsigned i = 0; i < size; i++) value |= static_cast<uint64_t>(static_cast<uint8_t>(data[offset + i])) << (8 * i);
        return value;
    }

    std::string text(uint64_t offset) const {
        if (offset >= data.size()) fatal("truncated library '" + path + "'");
        return data.substr(offset, data.find('\0', offset) - offset);
    }
};

struct Section {
    uint64_t offset = 0;
    uint64_t size = 0;
    unsigned link = 0;
};

static Definitions read_library(const fs::path &path) {
    std::string data;
    if (!read_file(path, data)) fatal("unable to read '" + path.string() + "'");
    if (data.compare(0, 6, "\177ELF\2\1") != 0) fatal("'" + path.string() + "' is not a 64-bit little-endian library");
    Elf elf{data, path.string()};

    const uint64_t dynamic_symbols = 11, version_definitions = 0x6ffffffd, symbol_versions = 0x6fffffff;
    uint64_t table = elf.read(40, 8);
    std::vector<Section> sections;
    std::map<uint64_t, Section> by_type;
    for (uint64_t i = 0, count = elf.read(60, 2); i < count; i++) {
        uint64_t header = table + 64 * i;
        Section section;
        section.offset = elf.read(header + 24, 8);
        section.size = elf.read(header + 32, 8);
        section.link = static_cast<unsigned>(elf.read(header + 40, 4));
        sections.push_back(section);
        by_type[elf.read(header + 4, 4)] = section;
    }
    for (uint64_t type : {dynamic_symbols, version_definitions, symbol_versions})
        if (!by_type.count(type) || by_type[type].link >= sections.size())
            fatal("'" + path.string() + "' has no symbol versions");

    std::map<uint64_t, std::string> versions;
    uint64_t version_names = sections[by_type[version_definitions].link].offset;
    for (uint64_t offset = by_type[version_definitions].offset;;) {
        uint64_t name = elf.read(offset + elf.read(offset + 12, 4), 4);
        versions[elf.read(offset + 4, 2)] = elf.text(version_names + name);
        uint64_t next = elf.read(offset + 16, 4);
        if (next == 0) break;
        offset += next;
    }

    Definitions definitions;
    const Section &symbols = by_type[dynamic_symbols];
    uint64_t names = sections[symbols.link].offset;
    for (uint64_t i = 0; i < symbols.size / 24; i++) {
        uint64_t symbol = symbols.offset + 24 * i;
        uint64_t section = elf.read(symbol + 6, 2);
        if (section == 0 || section == 0xfff1) continue;
        uint64_t index = elf.read(by_type[symbol_versions].offset + 2 * i, 2);
        auto version = versions.find(index & 0x7fff);
        if (version == versions.end() || !starts_with(version->second, "GLIBC_2")) continue;
        definitions[elf.text(names + elf.read(symbol, 4))][version->second] = (index & 0x8000) == 0;
    }
    return definitions;
}

static fs::path find_library(const fs::path &root, const std::string &library) {
    fs::path best;
    for (const fs::path &file : list_files(root)) {
        std::string name = file.filename().string();
        bool matches = library == "ld" ? starts_with(name, "ld-linux") || (starts_with(name, "ld-2.") && ends_with(name, ".so"))
                                       : starts_with(name, "lib" + library + ".so.") ||
                                             (starts_with(name, "lib" + library + "-") && ends_with(name, ".so") &&
                                              name.find_first_not_of("0123456789.", library.size() + 4) == name.size() - 2);
        if (!matches || fs::is_symlink(root / file)) continue;
        auto depth = [](const fs::path &path) { return std::distance(path.begin(), path.end()); };
        if (best.empty() || depth(file) < depth(best)) best = file;
    }
    return best.empty() ? best : root / best;
}

static std::string symbol_version(const GlibcAbilists &abilists, unsigned version) {
    return "GLIBC_" + versionText(abilists.versions[version], '.');
}

static std::set<std::string> version_names(const GlibcAbilists &abilists, const GlibcSymbol &symbol) {
    std::set<std::string> names;
    for (const auto &entry : symbol.sizes) names.insert(symbol_version(abilists, entry.first));
    return names;
}

struct Evidence {
    std::map<unsigned, bool> holds;
    std::set<unsigned> needed;

    void add(unsigned version, bool value, bool need) {
        auto entry = holds.emplace(version, value);
        entry.first->second = entry.first->second && value;
        if (need) needed.insert(version);
    }

    bool since(unsigned &version) const {
        bool found = false;
        for (auto entry = holds.rbegin(); entry != holds.rend() && entry->second; ++entry) {
            if (!needed.count(entry->first)) continue;
            version = entry->first;
            found = true;
        }
        return found;
    }
};

using SymbolKey = std::pair<unsigned, std::string>;

static std::map<SymbolKey, const GlibcSymbol *> index_symbols(const std::vector<GlibcSymbol> &symbols) {
    std::map<SymbolKey, const GlibcSymbol *> index;
    for (const GlibcSymbol &symbol : symbols) index[{symbol.library, symbol.name}] = &symbol;
    return index;
}

static void add_changes(const std::map<SymbolKey, Evidence> &evidence, GlibcChange::Kind kind, const GlibcAbilists &abilists,
                        const std::string &target, std::vector<GlibcChange> &changes) {
    for (const auto &entry : evidence) {
        unsigned version = 0;
        if (entry.second.since(version))
            changes.push_back({kind, entry.first.first, entry.first.second, abilists.versions[version], 0, target});
    }
}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: update_glibc_symbols <directory of <version>-<arch> package trees> <tonic repository>\n");
        return 1;
    }
    fs::path glibc = fs::path(argv[2]) / "lib/libc/glibc";
    std::string contents, error;
    if (!read_file(glibc / "abilists", contents)) fatal("unable to read '" + (glibc / "abilists").string() + "'");
    GlibcAbilists abilists;
    if (!readGlibcAbilists(contents, abilists, error)) fatal(error);

    std::vector<Release> releases;
    std::map<size_t, std::set<unsigned>> covered;
    std::vector<fs::path> directories;
    for (const fs::directory_entry &entry : fs::directory_iterator(argv[1]))
        if (entry.is_directory()) directories.push_back(entry.path());
    std::sort(directories.begin(), directories.end());
    for (const fs::path &directory : directories) {
        Release release;
        release.name = directory.filename().string();
        size_t dash = release.name.find('-');
        std::string target = dash == std::string::npos ? "" : release.name.substr(dash + 1) + "-linux-gnu";
        release.target = std::find(abilists.targets.begin(), abilists.targets.end(), target) - abilists.targets.begin();
        release.version = 0;
        while (release.version < abilists.versions.size() &&
               versionText(abilists.versions[release.version], '.') != release.name.substr(0, dash))
            release.version++;
        if (release.target == abilists.targets.size() || release.version == abilists.versions.size())
            fatal("'" + release.name + "' is not a glibc version and architecture that abilists lists");
        for (unsigned library = 0; library < abilists.libraries.size(); library++) {
            if (isGlibcLibraryMerged(glibcLibraries[library], abilists.versions[release.version])) continue;
            const std::string &name = abilists.libraries[library];
            fs::path path = find_library(directory, name);
            if (path.empty()) fatal("no lib" + name + " in '" + release.name + "'");
            release.libraries[library] = read_library(path);
        }
        if (!listGlibcSymbols(abilists, release.target, release.version, release.listed, error)) fatal(error);
        covered[release.target].insert(release.version);
        releases.push_back(std::move(release));
    }
    if (releases.empty()) fatal("no package trees in '" + std::string(argv[1]) + "'");
    for (const auto &target : covered)
        for (unsigned version = *target.second.begin(); version < abilists.versions.size(); version++)
            if (!target.second.count(version))
                fatal("no package for glibc " + versionText(abilists.versions[version], '.') + " on " + abilists.targets[target.first]);

    std::vector<GlibcChange> changes;
    std::map<std::pair<SymbolKey, unsigned>, Evidence> moves;
    std::map<std::string, std::set<unsigned>> homes;
    for (const Release &release : releases)
        for (const GlibcSymbol &symbol : release.listed) homes[symbol.name].insert(symbol.library);
    for (const Release &release : releases) {
        auto listed = index_symbols(release.listed);
        for (const auto &library : release.libraries) {
            for (const auto &definition : library.second) {
                std::set<std::string> known, real;
                for (const auto &version : definition.second) real.insert(version.first);
                auto self = listed.find({library.first, definition.first});
                if (self != listed.end()) known = version_names(abilists, *self->second);
                auto others = homes.find(definition.first);
                if (others == homes.end()) continue;
                for (unsigned from : others->second) {
                    auto source = listed.find({from, definition.first});
                    if (from == library.first || source == listed.end()) continue;
                    std::set<std::string> joined = version_names(abilists, *source->second);
                    joined.insert(known.begin(), known.end());
                    moves[{{library.first, definition.first}, from}].add(release.version, joined == real, known != real);
                }
            }
        }
    }
    for (const auto &move : moves) {
        unsigned version = 0;
        if (move.second.since(version))
            changes.push_back({GlibcChange::Moved, move.first.first.first, move.first.first.second, abilists.versions[version], move.first.second, ""});
    }

    struct States {
        std::map<SymbolKey, Evidence> hidden;
        std::map<SymbolKey, Evidence> removed;
    };
    States everywhere;
    std::map<size_t, States> by_target;
    for (const Release &release : releases) {
        std::vector<GlibcSymbol> symbols = release.listed;
        applyGlibcChanges(abilists, changes, release.target, release.version, symbols);
        for (const GlibcSymbol &symbol : symbols) {
            auto library = release.libraries.find(symbol.library);
            if (library == release.libraries.end()) continue;
            auto definition = library->second.find(symbol.name);
            bool present = definition != library->second.end();
            bool linkable = false;
            if (present)
                for (const auto &version : definition->second) linkable = linkable || version.second;
            for (States *states : {&everywhere, &by_target[release.target]}) {
                states->removed[{symbol.library, symbol.name}].add(release.version, !present, true);
                states->hidden[{symbol.library, symbol.name}].add(release.version, !linkable, true);
            }
        }
    }
    std::map<SymbolKey, Version> unlinkable, removed;
    auto add_states = [&](const States &states, const std::string &target) {
        auto is_new = [&](std::map<SymbolKey, Version> &known, const GlibcChange &change) {
            auto entry = known.find({change.library, change.symbol});
            if (entry != known.end() && compareVersions(entry->second, change.since) <= 0) return false;
            if (target.empty()) known[{change.library, change.symbol}] = change.since;
            return true;
        };
        std::vector<GlibcChange> hides, removals;
        add_changes(states.hidden, GlibcChange::Hidden, abilists, target, hides);
        add_changes(states.removed, GlibcChange::Removed, abilists, target, removals);
        std::map<SymbolKey, Version> gone;
        for (const GlibcChange &change : removals) {
            if (!is_new(removed, change)) continue;
            gone[{change.library, change.symbol}] = change.since;
            changes.push_back(change);
        }
        for (const GlibcChange &change : hides) {
            auto removal = gone.find({change.library, change.symbol});
            if (is_new(unlinkable, change) && (removal == gone.end() || compareVersions(change.since, removal->second) < 0))
                changes.push_back(change);
        }
    };
    add_states(everywhere, "");
    for (const auto &target : by_target) add_states(target.second, abilists.targets[target.first]);

    std::string output;
    for (const GlibcChange &change : changes) output += writeGlibcChange(abilists, change);
    write_file(glibc / "symbol-changes", output);

    for (const Release &release : releases) {
        std::vector<GlibcSymbol> symbols = release.listed;
        applyGlibcChanges(abilists, changes, release.target, release.version, symbols);
        auto expected = index_symbols(symbols);
        for (const auto &library : release.libraries) {
            std::set<std::string> names;
            for (const auto &definition : library.second) names.insert(definition.first);
            for (const auto &symbol : expected)
                if (symbol.first.first == library.first) names.insert(symbol.first.second);
            for (const std::string &name : names) {
                std::string real, stub;
                auto definition = library.second.find(name);
                if (definition != library.second.end())
                    for (const auto &version : definition->second)
                        real += (version.second ? " @@" : " @") + version.first;
                auto symbol = expected.find({library.first, name});
                if (symbol != expected.end()) {
                    std::map<std::string, bool> versions;
                    for (const auto &entry : symbol->second->sizes)
                        versions[symbol_version(abilists, entry.first)] = !symbol->second->hidden && entry.first == symbol->second->sizes.rbegin()->first;
                    for (const auto &version : versions) stub += (version.second ? " @@" : " @") + version.first;
                }
                if (real != stub)
                    warn(release.name + " " + abilists.libraries[library.first] + " " + name + ": library has" +
                         (real.empty() ? " nothing" : real) + ", stub has" + (stub.empty() ? " nothing" : stub));
            }
        }
    }
    return 0;
}
