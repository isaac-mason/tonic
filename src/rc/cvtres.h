#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "rc/res.h"
#include "rc/utils.h"

namespace rc {
namespace cvtres {

enum class CoffMachine : uint16_t {
    UNKNOWN = 0x0,
    ALPHA = 0x184,
    ALPHA64 = 0x284,
    AM33 = 0x1d3,
    AMD64 = 0x8664,
    ARM = 0x1c0,
    ARM64 = 0xaa64,
    ARM64EC = 0xA641,
    ARM64X = 0xA64E,
    ARMNT = 0x1c4,
    EBC = 0xebc,
    I386 = 0x14c,
    IA64 = 0x200,
    LOONGARCH32 = 0x6232,
    LOONGARCH64 = 0x6264,
    M32R = 0x9041,
    MIPS16 = 0x266,
    MIPSFPU = 0x366,
    MIPSFPU16 = 0x466,
    POWERPC = 0x1f0,
    POWERPCFP = 0x1f1,
    R3000BE = 0x160,
    R3000 = 0x162,
    R4000 = 0x166,
    R10000 = 0x168,
    RISCV32 = 0x5032,
    RISCV64 = 0x5064,
    RISCV128 = 0x5128,
    SH3 = 0x1a2,
    SH3DSP = 0x1a3,
    SH4 = 0x1a6,
    SH5 = 0x1a8,
    THUMB = 0x1c2,
    WCEMIPSV2 = 0x169,
};

struct Resource {
    res::NameOrOrdinal type_value;
    res::NameOrOrdinal name_value;
    uint32_t data_version;
    res::MemoryFlags memory_flags;
    res::Language language;
    uint32_t version;
    uint32_t characteristics;
    std::vector<uint8_t> data;

    void deinit();
    bool is32BitPreface() const;
    bool isDlgInclude() const;
};

enum class ParseResError {
    Ok,
    OutOfMemory,
    InvalidPreface,
    ImpossibleSize,
    HeaderSizeMismatch,
    ReadFailed,
    EndOfStream,
};

struct ParsedResources {
    std::vector<Resource> list;

    static ParsedResources init();
    void deinit();
};

struct ParseResOptions {
    bool skip_zero_data_resources = true;
    bool skip_dlginclude_resources = true;
    uint64_t max_size;
};

ParseResError parseRes(utils::Reader *reader, ParseResOptions options, ParsedResources &out);
ParseResError parseResInto(ParsedResources *resources, utils::Reader *reader, ParseResOptions options);

struct ResourceAndSize {
    Resource resource;
    uint64_t total_size;
};

ParseResError parseResource(utils::Reader *reader, uint64_t max_size, ResourceAndSize &out);
ParseResError parseNameOrOrdinal(utils::Reader *reader, res::NameOrOrdinal &out);

struct CoffOptions {
    CoffMachine target = CoffMachine::AMD64;
    int64_t timestamp = 0;
    bool read_only = false;
    std::optional<std::string> define_external_symbol = std::nullopt;
    bool fold_duplicate_data = false;
};

struct Diagnostics {
    enum class Tag { none, duplicate_resource, overflow_resource };

    Tag tag = Tag::none;
    union {
        std::monostate none;
        size_t duplicate_resource;
        size_t overflow_resource;
    };
};

enum class WriteCoffError {
    Ok,
    OutOfMemory,
    DuplicateResource,
    ResourceDataTooLong,
    TotalResourceDataTooLong,
    StringTableOverflow,
    WriteFailed,
};

WriteCoffError writeCoff(
    utils::Writer *writer, const std::vector<Resource> &resources,
    CoffOptions options, Diagnostics *diagnostics);

struct ResourceDirectoryTable {
    uint32_t characteristics;
    uint32_t timestamp;
    uint16_t major_version;
    uint16_t minor_version;
    uint16_t number_of_name_entries;
    uint16_t number_of_id_entries;
};

struct ResourceDirectoryEntry {
    struct Entry {
        struct NameOffset {
            uint32_t address : 31;
            bool to_string : 1 = true;
        };
        union {
            NameOffset name_offset;
            uint32_t integer_id;
        };
    };
    struct Offset {
        uint32_t address : 31;
        bool to_subdirectory : 1;
    };

    Entry entry;
    Offset offset;

    utils::Writer::Error writeCoff(utils::Writer *writer) const;
};

struct ResourceDataEntry {
    uint32_t data_rva;
    uint32_t size;
    uint32_t codepage;
    uint32_t reserved = 0;
};

struct supported_targets {
    enum class Arch {
        x64,
        x86,
        arm,
        arm64,
        arm64ec,
        arm64x,
        ia64,
        ebc,
        amd64,
        i386,
        armnt,
        x86_64,
        aarch64,
    };

    inline static constexpr std::array<Arch, 13> ordered_for_display = {
        Arch::x64,
        Arch::x86_64,
        Arch::amd64,
        Arch::x86,
        Arch::i386,
        Arch::arm64,
        Arch::aarch64,
        Arch::arm,
        Arch::armnt,
        Arch::arm64ec,
        Arch::arm64x,
        Arch::ia64,
        Arch::ebc,
    };

    static constexpr size_t longest_name = 7;

    static std::optional<uint16_t> rvaRelocationTypeIndicator(CoffMachine target);
    static bool isSupported(CoffMachine target);
};

CoffMachine toCoffMachineType(supported_targets::Arch arch);
std::string_view description(supported_targets::Arch arch);
std::optional<supported_targets::Arch> fromStringIgnoreCase(std::string_view str);

} // namespace cvtres
} // namespace rc
