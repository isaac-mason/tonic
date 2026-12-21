#include "tool_support.h"

#include <cstdint>
#include <cstring>
#include <map>

using namespace tool;

namespace {

enum Arch {
    AARCH64,
    ARM,
    I386,
    HEXAGON,
    LOONGARCH64,
    MIPS,
    MIPS64,
    MIPSN32,
    POWERPC,
    POWERPC64,
    RISCV32,
    RISCV64,
    S390X,
    X86_64,
    ARCH_COUNT,
};

const char *const arch_names[ARCH_COUNT] = {"aarch64", "arm", "i386", "hexagon", "loongarch64", "mips", "mips64", "mipsn32", "powerpc", "powerpc64", "riscv32", "riscv64", "s390x", "x86_64"};

enum Family {
    FAMILY_AARCH64,
    FAMILY_ARM,
    FAMILY_HEXAGON,
    FAMILY_LOONGARCH,
    FAMILY_MIPS,
    FAMILY_POWERPC,
    FAMILY_RISCV,
    FAMILY_S390X,
    FAMILY_X86,
};

const char *const family_names[] = {"aarch64", "arm", "hexagon", "loongarch", "mips", "powerpc", "riscv", "s390x", "x86"};

const unsigned STB_GLOBAL = 1;
const unsigned STB_WEAK = 2;
const unsigned STT_NOTYPE = 0;
const unsigned STT_OBJECT = 1;
const unsigned STT_FUNC = 2;
const unsigned STV_DEFAULT = 0;
const unsigned STV_INTERNAL = 1;
const unsigned STV_HIDDEN = 2;
const unsigned STV_PROTECTED = 3;
const unsigned SHN_UNDEF = 0;

int pointer_size(Arch arch) {
    switch (arch) {
    case ARM:
    case HEXAGON:
    case I386:
    case MIPS:
    case MIPSN32:
    case POWERPC:
    case RISCV32:
        return 4;
    default:
        return 8;
    }
}

bool is_time32(Arch arch) {
    return arch == ARM || arch == I386 || arch == MIPS || arch == MIPSN32 || arch == POWERPC;
}

Family family_of(Arch arch) {
    switch (arch) {
    case AARCH64: return FAMILY_AARCH64;
    case ARM: return FAMILY_ARM;
    case I386:
    case X86_64: return FAMILY_X86;
    case HEXAGON: return FAMILY_HEXAGON;
    case LOONGARCH64: return FAMILY_LOONGARCH;
    case MIPS:
    case MIPS64:
    case MIPSN32: return FAMILY_MIPS;
    case POWERPC:
    case POWERPC64: return FAMILY_POWERPC;
    case RISCV32:
    case RISCV64: return FAMILY_RISCV;
    case S390X: return FAMILY_S390X;
    default: break;
    }
    return FAMILY_X86;
}

struct MultiSym {
    uint64_t size[ARCH_COUNT] = {};
    bool present[ARCH_COUNT] = {};
    unsigned binding[ARCH_COUNT] = {};
    unsigned section = 0;
    unsigned type = 0;
    unsigned visibility = 0;

    int single_arch() const {
        int result = -1;
        for (int arch = 0; arch < ARCH_COUNT; arch++) {
            if (present[arch]) {
                if (result != -1) return -1;
                result = arch;
            }
        }
        return result;
    }

    int family() const {
        int result = -1;
        for (int arch = 0; arch < ARCH_COUNT; arch++) {
            if (present[arch]) {
                int candidate = family_of(static_cast<Arch>(arch));
                if (result != -1 && candidate != result) return -1;
                result = candidate;
            }
        }
        return result;
    }

    bool all_present() const {
        for (int arch = 0; arch < ARCH_COUNT; arch++) {
            if (!present[arch]) return false;
        }
        return true;
    }

    bool time32_only() const {
        for (int arch = 0; arch < ARCH_COUNT; arch++) {
            if (present[arch] != is_time32(static_cast<Arch>(arch))) return false;
        }
        return true;
    }

    bool common_size(uint64_t &out) const {
        bool have = false;
        for (int arch = 0; arch < ARCH_COUNT; arch++) {
            if (!present[arch]) continue;
            if (have && size[arch] != out) return false;
            out = size[arch];
            have = true;
        }
        return true;
    }

    bool common_binding(unsigned &out) const {
        bool have = false;
        for (int arch = 0; arch < ARCH_COUNT; arch++) {
            if (!present[arch]) continue;
            if (have && binding[arch] != out) return false;
            out = binding[arch];
            have = true;
        }
        return true;
    }

    bool is_pointer_size(int multiple) const {
        for (int arch = 0; arch < ARCH_COUNT; arch++) {
            if (present[arch] && size[arch] != static_cast<uint64_t>(pointer_size(static_cast<Arch>(arch)) * multiple)) return false;
        }
        return true;
    }

    bool is_weak64() const {
        for (int arch = 0; arch < ARCH_COUNT; arch++) {
            unsigned expected = pointer_size(static_cast<Arch>(arch)) == 4 ? STB_GLOBAL : STB_WEAK;
            if (present[arch] && binding[arch] != expected) return false;
        }
        return true;
    }

    bool is_weak_time64() const {
        for (int arch = 0; arch < ARCH_COUNT; arch++) {
            unsigned expected = is_time32(static_cast<Arch>(arch)) ? STB_GLOBAL : STB_WEAK;
            if (present[arch] && binding[arch] != expected) return false;
        }
        return true;
    }
};

struct SymbolTable {
    std::vector<std::string> names;
    std::vector<MultiSym> values;
    std::map<std::string, size_t> index;
};

struct Sections {
    std::vector<std::string> names;
    std::map<std::string, size_t> index;
};

struct Bytes {
    const std::string &data;
    bool big_endian;

    uint64_t read(size_t offset, int width) const {
        if (offset + width > data.size()) fatal("truncated ELF file");
        uint64_t value = 0;
        for (int i = 0; i < width; i++) {
            unsigned char byte = static_cast<unsigned char>(data[offset + (big_endian ? i : width - 1 - i)]);
            value = (value << 8) | byte;
        }
        return value;
    }
};

std::string arch_set_name(const MultiSym &symbol) {
    for (int arch = 0; arch < ARCH_COUNT; arch++) {
        if (symbol.present[arch]) return arch_names[arch];
    }
    return "(none)";
}

void parse_elf(const std::string &data, Arch arch, SymbolTable &symbols, Sections &sections) {
    if (data.size() < 64 || data.compare(0, 4, "\x7f" "ELF") != 0) fatal(std::string("not an ELF file: ") + arch_names[arch]);
    bool is_64 = data[4] == 2;
    bool big = data[5] == 2;
    Bytes bytes{data, big};
    size_t shoff = bytes.read(is_64 ? 0x28 : 0x20, is_64 ? 8 : 4);
    size_t shentsize = bytes.read(is_64 ? 0x3a : 0x2e, 2);
    size_t shnum = bytes.read(is_64 ? 0x3c : 0x30, 2);
    size_t shstrndx = bytes.read(is_64 ? 0x3e : 0x32, 2);
    int word = is_64 ? 8 : 4;

    struct Shdr {
        size_t name, offset, size, link;
    };
    std::vector<Shdr> shdrs(shnum);
    for (size_t i = 0; i < shnum; i++) {
        size_t base = shoff + i * shentsize;
        shdrs[i].name = bytes.read(base, 4);
        shdrs[i].offset = bytes.read(base + (is_64 ? 0x18 : 0x10), word);
        shdrs[i].size = bytes.read(base + (is_64 ? 0x20 : 0x14), word);
        shdrs[i].link = bytes.read(base + (is_64 ? 0x28 : 0x18), 4);
    }
    size_t shstrtab = shdrs[shstrndx].offset;
    auto cstring = [&](size_t offset) {
        return std::string(data.c_str() + offset);
    };

    std::vector<unsigned> section_index_map(shnum);
    size_t dynsym_index = 0;
    for (size_t i = 0; i < shnum; i++) {
        std::string name = cstring(shstrtab + shdrs[i].name);
        if (name == ".dynsym") dynsym_index = i;
        auto found = sections.index.find(name);
        if (found == sections.index.end()) {
            sections.index[name] = sections.names.size();
            sections.names.push_back(name);
            section_index_map[i] = static_cast<unsigned>(sections.names.size() - 1);
        } else {
            section_index_map[i] = static_cast<unsigned>(found->second);
        }
    }
    if (dynsym_index == 0) fatal("did not find the .dynsym section");

    size_t entry_size = is_64 ? 24 : 16;
    size_t count = shdrs[dynsym_index].size / entry_size;
    size_t dynstr = shdrs[shdrs[dynsym_index].link].offset;

    struct Sym {
        size_t name;
        unsigned info, other;
        unsigned section;
        uint64_t value, size;
    };
    std::vector<Sym> dyn;
    for (size_t i = 0; i < count; i++) {
        size_t base = shdrs[dynsym_index].offset + i * entry_size;
        Sym sym;
        sym.name = bytes.read(base, 4);
        if (is_64) {
            sym.info = static_cast<unsigned>(bytes.read(base + 4, 1));
            sym.other = static_cast<unsigned>(bytes.read(base + 5, 1));
            sym.section = static_cast<unsigned>(bytes.read(base + 6, 2));
            sym.value = bytes.read(base + 8, 8);
            sym.size = bytes.read(base + 16, 8);
        } else {
            sym.value = bytes.read(base + 4, 4);
            sym.size = bytes.read(base + 8, 4);
            sym.info = static_cast<unsigned>(bytes.read(base + 12, 1));
            sym.other = static_cast<unsigned>(bytes.read(base + 13, 1));
            sym.section = static_cast<unsigned>(bytes.read(base + 14, 2));
        }
        dyn.push_back(sym);
    }
    std::stable_sort(dyn.begin(), dyn.end(), [](const Sym &a, const Sym &b) { return a.value < b.value; });

    for (const Sym &sym : dyn) {
        std::string name = cstring(dynstr + sym.name);
        unsigned type = sym.info & 0xf;
        unsigned binding = (sym.info >> 4) & 0xf;
        unsigned visibility = sym.other & 0x7;
        if (sym.size == 0) warn(std::string(arch_names[arch]) + ": symbol '" + name + "' has size 0");
        if (sym.section == SHN_UNDEF) continue;
        if (binding != STB_GLOBAL && binding != STB_WEAK) continue;
        if (type != STT_NOTYPE && type != STT_FUNC && type != STT_OBJECT) continue;
        if (visibility == STV_INTERNAL || visibility == STV_HIDDEN) continue;

        unsigned section = section_index_map[sym.section];
        auto found = symbols.index.find(name);
        MultiSym *entry;
        if (found != symbols.index.end()) {
            entry = &symbols.values[found->second];
            if (entry->section != section) {
                fatal("symbol '" + name + "' in arch " + arch_names[arch] + " is in section " + sections.names[section] + " but in arch " + arch_set_name(*entry) + " is in section " + sections.names[entry->section]);
            }
            if (entry->type != type) {
                if (type == STT_NOTYPE) {
                    warn("symbol '" + name + "' in arch " + arch_names[arch] + " has a different type; going with the one that is not STT_NOTYPE");
                } else if (entry->type == STT_NOTYPE) {
                    warn("symbol '" + name + "' in arch " + arch_names[arch] + " has a different type; going with the one that is not STT_NOTYPE");
                    entry->type = type;
                } else {
                    fatal("symbol '" + name + "' in arch " + arch_names[arch] + " has type " + std::to_string(type) + " but in arch " + arch_set_name(*entry) + " has type " + std::to_string(entry->type));
                }
            }
            if (entry->visibility != visibility) {
                fatal("symbol '" + name + "' in arch " + arch_names[arch] + " has a different visibility than in arch " + arch_set_name(*entry));
            }
        } else {
            symbols.index[name] = symbols.names.size();
            symbols.names.push_back(name);
            symbols.values.emplace_back();
            entry = &symbols.values.back();
            entry->section = section;
            entry->type = type;
            entry->visibility = visibility;
        }
        entry->present[arch] = true;
        entry->size[arch] = sym.size;
        entry->binding[arch] = binding;
    }
}

enum class State { All, Single, Multi, Family, Time32 };

}

int main(int argc, char **argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <directory of per-architecture musl builds>\n", argv[0]);
        return 1;
    }
    std::string build_all = argv[1];
    SymbolTable symbols;
    Sections sections;
    for (int arch = 0; arch < ARCH_COUNT; arch++) {
        std::string path = build_all + "/" + arch_names[arch] + "/lib/libc.so";
        std::string data;
        if (!read_file(path, data)) fatal("unable to read '" + path + "'");
        parse_elf(data, static_cast<Arch>(arch), symbols, sections);
    }

    std::string out;
    out +=
        "#ifdef PTR64\n"
        "#define WEAK64 .weak\n"
        "#define PTR_SIZE_BYTES 8\n"
        "#define PTR2_SIZE_BYTES 16\n"
        "#else\n"
        "#define WEAK64 .globl\n"
        "#define PTR_SIZE_BYTES 4\n"
        "#define PTR2_SIZE_BYTES 8\n"
        "#endif\n"
        "\n"
        "#ifdef TIME32\n"
        "#define WEAKTIME64 .globl\n"
        "#else\n"
        "#define WEAKTIME64 .weak\n"
        "#endif\n"
        "\n";

    std::vector<size_t> order(symbols.names.size());
    for (size_t i = 0; i < order.size(); i++) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const std::string &section_a = sections.names[symbols.values[a].section];
        const std::string &section_b = sections.names[symbols.values[b].section];
        if (section_a != section_b) return section_a < section_b;
        return symbols.names[a] < symbols.names[b];
    });

    unsigned previous_section = 0xffff;
    State state = State::All;
    int state_arch = -1;
    int state_family = -1;
    for (size_t symbol_index : order) {
        const MultiSym &symbol = symbols.values[symbol_index];
        const std::string &name = symbols.names[symbol_index];

        if (symbol.section != previous_section) {
            previous_section = symbol.section;
            if (sections.names[symbol.section] == ".data.rel.ro") {
                out += ".section .data.rel.ro,\"aw\"\n";
            } else {
                out += sections.names[symbol.section] + "\n";
            }
        }

        int single = symbol.single_arch();
        int family = symbol.family();
        if (symbol.all_present()) {
            if (state != State::All) {
                out += "#endif\n";
                state = State::All;
            }
        } else if (single != -1) {
            if (state == State::All) {
                out += std::string("#ifdef ARCH_") + arch_names[single] + "\n";
                state = State::Single;
                state_arch = single;
            } else if (state != State::Single || state_arch != single) {
                out += std::string("#endif\n#ifdef ARCH_") + arch_names[single] + "\n";
                state = State::Single;
                state_arch = single;
            }
        } else if (family != -1) {
            if (state == State::All) {
                out += std::string("#ifdef FAMILY_") + family_names[family] + "\n";
                state = State::Family;
                state_family = family;
            } else if (state != State::Family || state_family != family) {
                out += std::string("#endif\n#ifdef FAMILY_") + family_names[family] + "\n";
                state = State::Family;
                state_family = family;
            }
        } else if (symbol.time32_only()) {
            if (state == State::All) {
                out += "#ifdef TIME32\n";
                state = State::Time32;
            } else if (state != State::Time32) {
                out += "#endif\n#ifdef TIME32\n";
                state = State::Time32;
            }
        } else {
            if (state != State::All) {
                out += "#endif\n";
            }
            state = State::Multi;
            bool first = true;
            out += "#if ";
            for (int arch = 0; arch < ARCH_COUNT; arch++) {
                if (symbol.present[arch]) continue;
                if (!first) out += " && ";
                first = false;
                out += std::string("!defined(ARCH_") + arch_names[arch] + ")";
            }
            out += "\n";
        }

        unsigned binding = 0;
        if (symbol.common_binding(binding)) {
            if (binding == STB_GLOBAL) {
                out += ".globl " + name + "\n";
            } else {
                out += ".weak " + name + "\n";
            }
        } else if (symbol.is_weak64()) {
            out += "WEAK64 " + name + "\n";
        } else if (symbol.is_weak_time64()) {
            out += "WEAKTIME64 " + name + "\n";
        } else {
            for (int arch = 0; arch < ARCH_COUNT; arch++) {
                std::fprintf(stderr, "symbol '%s' binding on %s: %u\n", name.c_str(), arch_names[arch], symbol.binding[arch]);
            }
        }

        if (symbol.type == STT_FUNC) {
            out += ".type " + name + ", %function;\n";
        } else if (symbol.type == STT_OBJECT) {
            out += ".type " + name + ", %object;\n";
            uint64_t size = 0;
            if (symbol.common_size(size)) {
                out += ".size " + name + ", " + std::to_string(size) + "\n";
            } else if (symbol.is_pointer_size(1)) {
                out += ".size " + name + ", PTR_SIZE_BYTES\n";
            } else if (symbol.is_pointer_size(2)) {
                out += ".size " + name + ", PTR2_SIZE_BYTES\n";
            } else {
                for (int arch = 0; arch < ARCH_COUNT; arch++) {
                    std::fprintf(stderr, "symbol '%s' size on %s: %llu\n", name.c_str(), arch_names[arch], static_cast<unsigned long long>(symbol.size[arch]));
                }
            }
        }

        if (symbol.visibility == STV_PROTECTED) {
            out += ".protected " + name + "\n";
        }

        out += name + ":\n";
    }

    if (state != State::All) {
        out += "#endif\n";
    }
    std::fwrite(out.data(), 1, out.size(), stdout);
    return 0;
}
