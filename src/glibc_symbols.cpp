#include "glibc_symbols.h"

#include <stdint.h>
#include <algorithm>
#include <sstream>
#include <tuple>
#include <utility>

namespace {

struct Reader {
    const std::string &data;
    size_t position;
    bool failed;

    uint8_t byte() {
        if (position >= data.size()) {
            failed = true;
            return 0;
        }
        return static_cast<uint8_t>(data[position++]);
    }

    unsigned u16() {
        unsigned low = byte();
        unsigned high = byte();
        return low | (high << 8);
    }

    unsigned size() {
        uint64_t result = 0;
        for (unsigned shift = 0;; shift += 7) {
            uint8_t value = byte();
            if (failed) return 0;
            if (shift < 64) result |= static_cast<uint64_t>(value & 0x7f) << shift;
            if ((value & 0x80) == 0) return static_cast<unsigned>(result);
        }
    }

    bool bit(size_t index) {
        bool set = false;
        for (size_t first = 0;; first += 7) {
            uint8_t value = byte();
            if (failed) return false;
            if (index >= first && index < first + 7) set = ((value >> (index - first)) & 1) != 0;
            if ((value & 0x80) == 0) return set;
        }
    }

    std::string text() {
        std::string result;
        while (true) {
            uint8_t value = byte();
            if (failed || value == 0) return result;
            result.push_back(static_cast<char>(value));
        }
    }
};

const char *const kindNames[] = {"moved", "hidden", "removed"};

bool parseVersion(const std::string &text, Version &version) {
    unsigned numbers[3] = {0, 0, 0};
    size_t part = 0;
    bool digit = false;
    for (char character : text) {
        if (character == '.') {
            if (!digit || ++part == 3) return false;
            digit = false;
        } else if (character >= '0' && character <= '9') {
            numbers[part] = numbers[part] * 10 + static_cast<unsigned>(character - '0');
            digit = true;
        } else {
            return false;
        }
    }
    version = {numbers[0], numbers[1], numbers[2]};
    return digit && part > 0;
}

bool findLibrary(const GlibcAbilists &abilists, const std::string &name, unsigned &library) {
    auto found = std::find(abilists.libraries.begin(), abilists.libraries.end(), name);
    library = static_cast<unsigned>(found - abilists.libraries.begin());
    return found != abilists.libraries.end();
}

}

const std::vector<GlibcLibrary> glibcLibraries = {
    {"m", 6, {0, 0, 0}},
    {"c", 6, {0, 0, 0}},
    {"ld", 2, {0, 0, 0}},
    {"resolv", 2, {0, 0, 0}},
    {"pthread", 0, {2, 34, 0}},
    {"dl", 2, {2, 34, 0}},
    {"rt", 1, {2, 34, 0}},
    {"util", 1, {2, 34, 0}},
};

bool isGlibcLibraryMerged(const GlibcLibrary &library, const Version &version) {
    return library.mergedIn.major != 0 && compareVersions(version, library.mergedIn) >= 0;
}

int compareVersions(const Version &a, const Version &b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    return 0;
}

std::string versionText(const Version &version, char separator) {
    std::string text = std::to_string(version.major) + separator + std::to_string(version.minor);
    if (version.patch != 0) text += separator + std::to_string(version.patch);
    return text;
}

bool readGlibcAbilists(std::string contents, GlibcAbilists &abilists, std::string &error) {
    abilists = GlibcAbilists();
    abilists.contents = std::move(contents);
    Reader reader{abilists.contents, 0, false};
    for (unsigned count = reader.byte(); count > 0; count--) abilists.libraries.push_back(reader.text());
    for (unsigned count = reader.byte(); count > 0; count--) {
        Version version;
        version.major = reader.byte();
        version.minor = reader.byte();
        version.patch = reader.byte();
        abilists.versions.push_back(version);
    }
    for (unsigned count = reader.byte(); count > 0; count--) abilists.targets.push_back(reader.text());
    abilists.inclusionsOffset = reader.position;
    if (reader.failed || abilists.versions.empty()) {
        error = "glibc abilists is truncated";
        return false;
    }
    for (size_t i = 0; i < std::max(abilists.libraries.size(), glibcLibraries.size()); i++) {
        if (i >= abilists.libraries.size() || i >= glibcLibraries.size() || abilists.libraries[i] != glibcLibraries[i].name) {
            error = "glibc abilists: invalid library name or index (" + std::to_string(i) + ")";
            return false;
        }
    }
    return true;
}

bool readGlibcChanges(const std::string &contents, const GlibcAbilists &abilists, std::vector<GlibcChange> &changes, std::string &error) {
    std::istringstream lines(contents);
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::string kind, library, symbol, since, from, target, extra;
        words >> kind >> library >> symbol >> since;
        GlibcChange change;
        size_t index = 0;
        while (index < 3 && kind != kindNames[index]) index++;
        change.kind = static_cast<GlibcChange::Kind>(index);
        change.symbol = symbol;
        bool valid = index < 3 && findLibrary(abilists, library, change.library) && parseVersion(since, change.since);
        if (valid && change.kind == GlibcChange::Moved) valid = (words >> from) && findLibrary(abilists, from, change.from);
        if (valid && (words >> target)) {
            valid = std::find(abilists.targets.begin(), abilists.targets.end(), target) != abilists.targets.end();
            change.target = target;
        }
        if (!valid || (words >> extra)) {
            error = "invalid glibc symbol change '" + line + "'";
            return false;
        }
        changes.push_back(change);
    }
    return true;
}

std::string writeGlibcChange(const GlibcAbilists &abilists, const GlibcChange &change) {
    std::string line = std::string(kindNames[change.kind]) + " " + abilists.libraries[change.library] + " " + change.symbol + " " +
                       versionText(change.since, '.');
    if (change.kind == GlibcChange::Moved) line += " " + abilists.libraries[change.from];
    if (!change.target.empty()) line += " " + change.target;
    return line + "\n";
}

bool listGlibcSymbols(const GlibcAbilists &abilists, size_t target, unsigned version, std::vector<GlibcSymbol> &symbols, std::string &error) {
    Reader reader{abilists.contents, abilists.inclusionsOffset, false};
    std::map<std::tuple<unsigned, bool, std::string>, size_t> positions;
    for (int pass = 0; pass < 2; pass++) {
        bool isObject = pass == 1;
        std::string name;
        bool haveName = false;
        for (unsigned count = reader.u16(); count > 0 && !reader.failed; count--) {
            if (!haveName) name = reader.text();
            bool applies = reader.bit(target);
            unsigned size = isObject ? reader.size() : 0;
            unsigned library = reader.byte();
            haveName = (library & 0x80) == 0;
            library &= 0x7f;
            if (library >= abilists.libraries.size()) reader.failed = true;
            bool last = false;
            while (!last && !reader.failed) {
                unsigned value = reader.byte();
                last = (value & 0x80) != 0;
                value &= 0x7f;
                if (value >= abilists.versions.size()) reader.failed = true;
                if (!applies || value > version || reader.failed) continue;
                auto position = positions.emplace(std::make_tuple(library, isObject, name), symbols.size());
                if (position.second) {
                    GlibcSymbol symbol;
                    symbol.library = library;
                    symbol.name = name;
                    symbol.isObject = isObject;
                    symbols.push_back(symbol);
                }
                symbols[position.first->second].sizes[value] = size;
            }
        }
    }
    if (reader.failed) {
        error = "glibc abilists is truncated";
        return false;
    }
    return true;
}

void applyGlibcChanges(const GlibcAbilists &abilists, const std::vector<GlibcChange> &changes, size_t target, unsigned version, std::vector<GlibcSymbol> &symbols) {
    std::map<std::pair<unsigned, std::string>, size_t> positions;
    for (size_t i = 0; i < symbols.size(); i++) positions[{symbols[i].library, symbols[i].name}] = i;
    std::vector<bool> removed(symbols.size(), false);
    for (int kind = GlibcChange::Moved; kind <= GlibcChange::Removed; kind++) {
        for (const GlibcChange &change : changes) {
            if (change.kind != kind || compareVersions(change.since, abilists.versions[version]) > 0) continue;
            if (!change.target.empty() && change.target != abilists.targets[target]) continue;
            auto symbol = positions.find({change.library, change.symbol});
            if (kind == GlibcChange::Moved) {
                auto source = positions.find({change.from, change.symbol});
                if (source == positions.end()) continue;
                if (symbol == positions.end()) {
                    GlibcSymbol moved = symbols[source->second];
                    moved.library = change.library;
                    positions[{change.library, change.symbol}] = symbols.size();
                    symbols.push_back(moved);
                    removed.push_back(false);
                } else {
                    GlibcSymbol &destination = symbols[symbol->second];
                    for (const auto &entry : symbols[source->second].sizes) destination.sizes.insert(entry);
                }
            } else if (symbol != positions.end()) {
                if (kind == GlibcChange::Hidden) symbols[symbol->second].hidden = true;
                else removed[symbol->second] = true;
            }
        }
    }
    size_t kept = 0;
    for (size_t i = 0; i < symbols.size(); i++) {
        if (removed[i]) continue;
        if (kept != i) symbols[kept] = std::move(symbols[i]);
        kept++;
    }
    symbols.resize(kept);
}
