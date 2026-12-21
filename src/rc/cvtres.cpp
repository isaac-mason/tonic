#include "rc/cvtres.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rc {
namespace cvtres {

namespace {

/// Reproduces compile.Compiler.numPaddingBytesNeeded.
uint8_t numPaddingBytesNeeded(uint32_t data_size) {
    return static_cast<uint8_t>((4u - data_size) % 4u);
}

ParseResError mapReaderError(utils::Reader::Error err) {
    switch (err) {
    case utils::Reader::Error::Ok: return ParseResError::Ok;
    case utils::Reader::Error::ReadFailed: return ParseResError::ReadFailed;
    case utils::Reader::Error::EndOfStream: return ParseResError::EndOfStream;
    }
    return ParseResError::ReadFailed;
}

WriteCoffError mapWriterError(utils::Writer::Error err) {
    switch (err) {
    case utils::Writer::Error::Ok: return WriteCoffError::Ok;
    case utils::Writer::Error::WriteFailed: return WriteCoffError::WriteFailed;
    }
    return WriteCoffError::WriteFailed;
}

WriteCoffError writeU8(utils::Writer *writer, uint8_t value) {
    return mapWriterError(writer->writeInt<uint8_t>(value));
}

WriteCoffError writeU16(utils::Writer *writer, uint16_t value) {
    return mapWriterError(writer->writeInt<uint16_t>(value));
}

WriteCoffError writeU32(utils::Writer *writer, uint32_t value) {
    return mapWriterError(writer->writeInt<uint32_t>(value));
}

WriteCoffError writeI16(utils::Writer *writer, int16_t value) {
    return mapWriterError(writer->writeInt<int16_t>(value));
}

WriteCoffError writeBytes(utils::Writer *writer, const void *data, size_t len) {
    return mapWriterError(writer->writeAll(
        std::string_view(reinterpret_cast<const char *>(data), len)));
}

WriteCoffError writeZeros(utils::Writer *writer, size_t count) {
    for (size_t i = 0; i < count; i++) {
        WriteCoffError err = writeU8(writer, 0);
        if (err != WriteCoffError::Ok) return err;
    }
    return WriteCoffError::Ok;
}

bool keyEqual(const res::NameOrOrdinal &a, const res::NameOrOrdinal &b) {
    if (a.tag != b.tag) return false;
    switch (a.tag) {
    case res::NameOrOrdinal::Tag::name: return a.name == b.name;
    case res::NameOrOrdinal::Tag::ordinal: return a.ordinal == b.ordinal;
    }
    return false;
}

bool keyEqual(const res::Language &a, const res::Language &b) {
    return a.asInt() == b.asInt();
}

bool keyEqual(const std::string &a, const std::string &b) {
    return a == b;
}

template <typename Key, typename Value>
struct OrderedMap {
    struct Entry {
        Key key;
        Value value;
    };
    std::vector<Entry> entries;

    size_t size() const { return entries.size(); }
    bool empty() const { return entries.empty(); }

    Entry *find(const Key &key) {
        for (Entry &entry : entries) {
            if (keyEqual(entry.key, key)) return &entry;
        }
        return nullptr;
    }

    const Entry *find(const Key &key) const {
        for (const Entry &entry : entries) {
            if (keyEqual(entry.key, key)) return &entry;
        }
        return nullptr;
    }
};

struct CoffSymbol {
    std::array<uint8_t, 8> name;
    uint32_t value;
    int16_t section_number;
    uint8_t base_type;
    uint8_t complex_type;
    uint8_t storage_class;
    uint8_t number_of_aux_symbols;
};

struct Relocation {
    uint32_t symbol_index;
    uint32_t data_offset;
    uint32_t relocation_address;
};

struct Relocations {
    std::vector<Relocation> list;
    uint32_t cur_symbol_index = 5;

    void add(uint32_t relocation_address, uint32_t data_offset) {
        list.push_back(Relocation{cur_symbol_index, data_offset, relocation_address});
        cur_symbol_index += 1;
    }
};

/// Does not do deduplication (only because there's no chance of duplicate strings in this
/// instance).
struct StringTable {
    std::vector<uint8_t> bytes;

    void deinit() { bytes.clear(); }

    /// Returns the byte offset of the string in the string table.
    WriteCoffError put(std::string_view string, uint32_t &out) {
        const size_t null_terminated_len = string.size() + 1;
        const uint32_t start_offset = totalByteLength();
        if (static_cast<uint64_t>(start_offset) + null_terminated_len > 0xFFFFFFFFu) {
            return WriteCoffError::StringTableOverflow;
        }
        for (char c : string) bytes.push_back(static_cast<uint8_t>(c));
        bytes.push_back(0);
        out = start_offset;
        return WriteCoffError::Ok;
    }

    /// Returns the total byte count of the string table, including the byte count of the size field.
    uint32_t totalByteLength() const {
        return static_cast<uint32_t>(4 + bytes.size());
    }
};

WriteCoffError writeSymbol(utils::Writer *writer, const CoffSymbol &symbol) {
    WriteCoffError err = writeBytes(writer, symbol.name.data(), symbol.name.size());
    if (err != WriteCoffError::Ok) return err;
    err = writeU32(writer, symbol.value);
    if (err != WriteCoffError::Ok) return err;
    err = writeI16(writer, symbol.section_number);
    if (err != WriteCoffError::Ok) return err;
    err = writeU8(writer, symbol.base_type);
    if (err != WriteCoffError::Ok) return err;
    err = writeU8(writer, symbol.complex_type);
    if (err != WriteCoffError::Ok) return err;
    err = writeU8(writer, symbol.storage_class);
    if (err != WriteCoffError::Ok) return err;
    return writeU8(writer, symbol.number_of_aux_symbols);
}

WriteCoffError writeSectionDefinition(
    utils::Writer *writer, uint32_t length, uint16_t number_of_relocations,
    uint16_t number_of_linenumbers, uint32_t checksum, uint16_t number,
    uint8_t selection) {
    WriteCoffError err = writeU32(writer, length);
    if (err != WriteCoffError::Ok) return err;
    err = writeU16(writer, number_of_relocations);
    if (err != WriteCoffError::Ok) return err;
    err = writeU16(writer, number_of_linenumbers);
    if (err != WriteCoffError::Ok) return err;
    err = writeU32(writer, checksum);
    if (err != WriteCoffError::Ok) return err;
    err = writeU16(writer, number);
    if (err != WriteCoffError::Ok) return err;
    err = writeU8(writer, selection);
    if (err != WriteCoffError::Ok) return err;
    return writeZeros(writer, 3);
}

struct RelocatableResource {
    const Resource *resource;
    size_t original_index;
};

using LanguageToResourceMap = OrderedMap<res::Language, RelocatableResource>;
using NameToLanguageMap = OrderedMap<res::NameOrOrdinal, LanguageToResourceMap>;

struct EntryTypeCounts {
    uint16_t names;
    uint16_t ids;
};

template <typename Map>
EntryTypeCounts entryTypeCounts(const Map &map) {
    uint16_t names = 0;
    uint16_t ordinals = 0;
    for (const auto &entry : map.entries) {
        if (entry.key.tag == res::NameOrOrdinal::Tag::name) {
            names += 1;
        } else {
            ordinals += 1;
        }
    }
    return EntryTypeCounts{names, ordinals};
}

WriteCoffError writeDirectoryTable(utils::Writer *w, uint16_t names, uint16_t ids) {
    WriteCoffError err = writeU32(w, 0);
    if (err != WriteCoffError::Ok) return err;
    err = writeU32(w, 0);
    if (err != WriteCoffError::Ok) return err;
    err = writeU16(w, 0);
    if (err != WriteCoffError::Ok) return err;
    err = writeU16(w, 0);
    if (err != WriteCoffError::Ok) return err;
    err = writeU16(w, names);
    if (err != WriteCoffError::Ok) return err;
    return writeU16(w, ids);
}

/// type -> name -> language
struct ResourceTree {
    OrderedMap<res::NameOrOrdinal, NameToLanguageMap> type_to_name_map;
    std::vector<res::NameOrOrdinal> rsrc_string_table;
    OrderedMap<std::string, uint32_t> deduplicated_data;
    std::vector<uint32_t> data_offsets;
    uint32_t rsrc02_len = 0;
    CoffOptions coff_options;

    struct Lengths {
        uint32_t level1;
        uint32_t level2;
        uint32_t level3;
        uint32_t data_entries;
        uint32_t strings;
        uint32_t padding;

        uint32_t rsrc01;
        uint32_t rsrc02;

        uint32_t stringsStart() const {
            return rsrc01 - strings - padding;
        }
    };

    size_t findStringIndex(const res::NameOrOrdinal &value) const {
        for (size_t i = 0; i < rsrc_string_table.size(); i++) {
            if (keyEqual(rsrc_string_table[i], value)) return i;
        }
        return static_cast<size_t>(-1);
    }

    bool containsString(const res::NameOrOrdinal &value) const {
        return findStringIndex(value) != static_cast<size_t>(-1);
    }

    WriteCoffError incrementRsrc02Len(const Resource &resource) {
        const uint32_t data_len = static_cast<uint32_t>(resource.data.size());
        const uint64_t aligned =
            ((static_cast<uint64_t>(data_len) + 7) / 8) * 8;
        if (aligned > 0xFFFFFFFFu) return WriteCoffError::ResourceDataTooLong;
        const uint32_t data_len_including_padding = static_cast<uint32_t>(aligned);
        if (rsrc02_len > 0xFFFFFFFFu - data_len_including_padding) {
            return WriteCoffError::TotalResourceDataTooLong;
        }
        rsrc02_len += data_len_including_padding;
        return WriteCoffError::Ok;
    }

    WriteCoffError put(const Resource &resource, size_t original_index) {
        auto *type_entry = type_to_name_map.find(resource.type_value);
        if (type_entry == nullptr) {
            type_to_name_map.entries.push_back(
                OrderedMap<res::NameOrOrdinal, NameToLanguageMap>::Entry{
                    resource.type_value, NameToLanguageMap{}});
            type_entry = &type_to_name_map.entries.back();
        }
        NameToLanguageMap &name_to_lang_map = type_entry->value;

        auto *name_entry = name_to_lang_map.find(resource.name_value);
        if (name_entry == nullptr) {
            name_to_lang_map.entries.push_back(
                NameToLanguageMap::Entry{resource.name_value, LanguageToResourceMap{}});
            name_entry = &name_to_lang_map.entries.back();
        }
        LanguageToResourceMap &lang_to_resources_map = name_entry->value;

        if (lang_to_resources_map.find(resource.language) != nullptr) {
            return WriteCoffError::DuplicateResource;
        }
        lang_to_resources_map.entries.push_back(LanguageToResourceMap::Entry{
            resource.language,
            RelocatableResource{&resource, original_index},
        });

        const size_t required = original_index + 1;
        if (data_offsets.size() < required) data_offsets.resize(required, 0);

        if (coff_options.fold_duplicate_data) {
            std::string key;
            if (!resource.data.empty()) {
                key.assign(
                    reinterpret_cast<const char *>(resource.data.data()),
                    resource.data.size());
            }
            auto *entry = deduplicated_data.find(key);
            if (entry == nullptr) {
                const uint32_t offset = rsrc02_len;
                deduplicated_data.entries.push_back(
                    OrderedMap<std::string, uint32_t>::Entry{std::move(key), offset});
                WriteCoffError err = incrementRsrc02Len(resource);
                if (err != WriteCoffError::Ok) return err;
                data_offsets[original_index] = offset;
            } else {
                data_offsets[original_index] = entry->value;
            }
        } else {
            data_offsets[original_index] = rsrc02_len;
            WriteCoffError err = incrementRsrc02Len(resource);
            if (err != WriteCoffError::Ok) return err;
        }

        if (resource.type_value.tag == res::NameOrOrdinal::Tag::name &&
            !containsString(resource.type_value)) {
            rsrc_string_table.push_back(resource.type_value);
        }
        if (resource.name_value.tag == res::NameOrOrdinal::Tag::name &&
            !containsString(resource.name_value)) {
            rsrc_string_table.push_back(resource.name_value);
        }
        return WriteCoffError::Ok;
    }

    Lengths dataLengths() const {
        Lengths lengths{};
        lengths.level1 = 0;
        lengths.level2 = 0;
        lengths.level3 = 0;
        lengths.data_entries = 0;
        lengths.strings = 0;
        lengths.padding = 0;
        lengths.rsrc02 = rsrc02_len;
        lengths.level1 += 16;
        for (const auto &type_entry : type_to_name_map.entries) {
            lengths.level1 += 8;
            lengths.level2 += 16;
            for (const auto &name_entry : type_entry.value.entries) {
                lengths.level2 += 8;
                lengths.level3 += 16;
                for (const auto &lang_entry : name_entry.value.entries) {
                    (void)lang_entry;
                    lengths.level3 += 8;
                    lengths.data_entries += 16;
                }
            }
        }
        for (const auto &value : rsrc_string_table) {
            lengths.strings += 2;
            lengths.strings += static_cast<uint32_t>(value.name.size() * 2);
        }
        lengths.rsrc01 = lengths.level1 + lengths.level2 + lengths.level3 +
                         lengths.data_entries + lengths.strings;
        lengths.padding = static_cast<uint32_t>((4u - lengths.rsrc01) % 4u);
        lengths.rsrc01 += lengths.padding;
        return lengths;
    }

    void sort() {
        auto lessName = [](const res::NameOrOrdinal &a, const res::NameOrOrdinal &b) {
            if (a.tag != b.tag) return a.tag == res::NameOrOrdinal::Tag::name;
            switch (a.tag) {
            case res::NameOrOrdinal::Tag::name: {
                const size_t n = a.name.size() < b.name.size() ? a.name.size() : b.name.size();
                for (size_t i = 0; i < n; i++) {
                    const uint16_t a_c = static_cast<uint16_t>(a.name[i]);
                    const uint16_t b_c = static_cast<uint16_t>(b.name[i]);
                    if (a_c < b_c) return true;
                    if (a_c > b_c) return false;
                }
                return a.name.size() < b.name.size();
            }
            case res::NameOrOrdinal::Tag::ordinal:
                return a.ordinal < b.ordinal;
            }
            return false;
        };
        std::sort(
            type_to_name_map.entries.begin(), type_to_name_map.entries.end(),
            [&lessName](const auto &a, const auto &b) {
                return lessName(a.key, b.key);
            });
        for (auto &type_entry : type_to_name_map.entries) {
            std::sort(
                type_entry.value.entries.begin(), type_entry.value.entries.end(),
                [&lessName](const NameToLanguageMap::Entry &a, const NameToLanguageMap::Entry &b) {
                    return lessName(a.key, b.key);
                });
        }
        auto lessLang = [](const res::Language &a, const res::Language &b) {
            return a.asInt() < b.asInt();
        };
        for (auto &type_entry : type_to_name_map.entries) {
            for (auto &name_entry : type_entry.value.entries) {
                std::sort(
                    name_entry.value.entries.begin(), name_entry.value.entries.end(),
                    [&lessLang](const LanguageToResourceMap::Entry &a,
                                const LanguageToResourceMap::Entry &b) {
                        return lessLang(a.key, b.key);
                    });
            }
        }
    }

    WriteCoffError writeCoff(
        utils::Writer *w, const std::vector<Resource> &resources_in_data_order,
        const Lengths &lengths, StringTable *coff_string_table,
        std::vector<CoffSymbol> &symbols_out) {
        symbols_out.clear();
        if (type_to_name_map.size() == 0) {
            return writeZeros(w, 16);
        }

        std::vector<NameToLanguageMap *> level2_list;
        std::vector<LanguageToResourceMap *> level3_list;
        std::vector<const RelocatableResource *> resources_list;
        Relocations relocations;

        std::vector<uint32_t> string_offsets(rsrc_string_table.size());
        const uint32_t strings_start = lengths.stringsStart();
        {
            uint32_t string_address = strings_start;
            for (size_t i = 0; i < rsrc_string_table.size(); i++) {
                const res::NameOrOrdinal &value = rsrc_string_table[i];
                string_offsets[i] = string_address;
                string_address += 2 + static_cast<uint32_t>(value.name.size() * 2);
            }
        }

        const uint32_t level2_start = lengths.level1;
        uint32_t level2_address = level2_start;
        {
            const EntryTypeCounts counts = entryTypeCounts(type_to_name_map);
            WriteCoffError err = writeDirectoryTable(w, counts.names, counts.ids);
            if (err != WriteCoffError::Ok) return err;

            for (auto &entry : type_to_name_map.entries) {
                const res::NameOrOrdinal &type_value = entry.key;
                uint32_t entry_bits;
                if (type_value.tag == res::NameOrOrdinal::Tag::name) {
                    const size_t index = findStringIndex(type_value);
                    assert(index != static_cast<size_t>(-1));
                    entry_bits = (string_offsets[index] & 0x7FFFFFFFu) | 0x80000000u;
                } else {
                    entry_bits = static_cast<uint32_t>(type_value.ordinal);
                }
                const uint32_t offset_bits =
                    (level2_address & 0x7FFFFFFFu) | 0x80000000u;
                err = writeU32(w, entry_bits);
                if (err != WriteCoffError::Ok) return err;
                err = writeU32(w, offset_bits);
                if (err != WriteCoffError::Ok) return err;
                level2_address += 16 + static_cast<uint32_t>(entry.value.size() * 8);

                level2_list.push_back(&entry.value);
            }
        }

        const uint32_t level3_start = level2_start + lengths.level2;
        uint32_t level3_address = level3_start;
        for (NameToLanguageMap *name_to_lang_map : level2_list) {
            const EntryTypeCounts counts = entryTypeCounts(*name_to_lang_map);
            WriteCoffError err = writeDirectoryTable(w, counts.names, counts.ids);
            if (err != WriteCoffError::Ok) return err;

            for (auto &entry : name_to_lang_map->entries) {
                const res::NameOrOrdinal &name_value = entry.key;
                uint32_t entry_bits;
                if (name_value.tag == res::NameOrOrdinal::Tag::name) {
                    const size_t index = findStringIndex(name_value);
                    assert(index != static_cast<size_t>(-1));
                    entry_bits = (string_offsets[index] & 0x7FFFFFFFu) | 0x80000000u;
                } else {
                    entry_bits = static_cast<uint32_t>(name_value.ordinal);
                }
                const uint32_t offset_bits =
                    (level3_address & 0x7FFFFFFFu) | 0x80000000u;
                err = writeU32(w, entry_bits);
                if (err != WriteCoffError::Ok) return err;
                err = writeU32(w, offset_bits);
                if (err != WriteCoffError::Ok) return err;
                level3_address += 16 + static_cast<uint32_t>(entry.value.size() * 8);

                level3_list.push_back(&entry.value);
            }
        }

        std::vector<uint32_t> reloc_addresses(resources_in_data_order.size());
        const uint32_t data_entries_start = level3_start + lengths.level3;
        uint32_t data_entry_address = data_entries_start;
        for (LanguageToResourceMap *lang_to_resources_map : level3_list) {
            const EntryTypeCounts counts{
                0,
                static_cast<uint16_t>(lang_to_resources_map->size()),
            };
            WriteCoffError err = writeDirectoryTable(w, counts.names, counts.ids);
            if (err != WriteCoffError::Ok) return err;

            for (auto &entry : lang_to_resources_map->entries) {
                const res::Language &language = entry.key;
                const uint32_t entry_bits = static_cast<uint32_t>(language.asInt());
                const uint32_t offset_bits = data_entry_address & 0x7FFFFFFFu;
                const RelocatableResource *reloc_resource = &entry.value;
                reloc_addresses[reloc_resource->original_index] = data_entry_address;

                err = writeU32(w, entry_bits);
                if (err != WriteCoffError::Ok) return err;
                err = writeU32(w, offset_bits);
                if (err != WriteCoffError::Ok) return err;
                data_entry_address += 16;

                resources_list.push_back(reloc_resource);
            }
        }

        for (size_t i = 0; i < resources_list.size(); i++) {
            const RelocatableResource *reloc_resource = resources_list[i];
            const Resource *orig_resource =
                &resources_in_data_order[reloc_resource->original_index];
            const uint32_t address = reloc_addresses[i];
            relocations.add(address, data_offsets[i]);
            WriteCoffError err = writeU32(w, 0);
            if (err != WriteCoffError::Ok) return err;
            err = writeU32(w, static_cast<uint32_t>(orig_resource->data.size()));
            if (err != WriteCoffError::Ok) return err;
            err = writeU32(w, 0);
            if (err != WriteCoffError::Ok) return err;
            err = writeU32(w, 0);
            if (err != WriteCoffError::Ok) return err;
        }

        for (const auto &value : rsrc_string_table) {
            WriteCoffError err = writeU16(w, static_cast<uint16_t>(value.name.size()));
            if (err != WriteCoffError::Ok) return err;
            for (char16_t unit : value.name) {
                err = writeU16(w, static_cast<uint16_t>(unit));
                if (err != WriteCoffError::Ok) return err;
            }
        }

        {
            WriteCoffError err = writeZeros(w, lengths.padding);
            if (err != WriteCoffError::Ok) return err;
        }

        for (const Relocation &relocation : relocations.list) {
            WriteCoffError err = writeU32(w, relocation.relocation_address);
            if (err != WriteCoffError::Ok) return err;
            err = writeU32(w, relocation.symbol_index);
            if (err != WriteCoffError::Ok) return err;
            std::optional<uint16_t> type =
                supported_targets::rvaRelocationTypeIndicator(coff_options.target);
            assert(type.has_value());
            err = writeU16(w, *type);
            if (err != WriteCoffError::Ok) return err;
        }

        if (coff_options.fold_duplicate_data) {
            for (const auto &entry : deduplicated_data.entries) {
                const uint8_t padding_bytes =
                    static_cast<uint8_t>((8u - entry.key.size() % 8u) % 8u);
                WriteCoffError err = writeBytes(w, entry.key.data(), entry.key.size());
                if (err != WriteCoffError::Ok) return err;
                err = writeZeros(w, padding_bytes);
                if (err != WriteCoffError::Ok) return err;
            }
        } else {
            for (const Resource &resource : resources_in_data_order) {
                const uint8_t padding_bytes =
                    static_cast<uint8_t>((8u - resource.data.size() % 8u) % 8u);
                WriteCoffError err =
                    writeBytes(w, resource.data.data(), resource.data.size());
                if (err != WriteCoffError::Ok) return err;
                err = writeZeros(w, padding_bytes);
                if (err != WriteCoffError::Ok) return err;
            }
        }

        symbols_out.resize(resources_list.size());
        for (size_t i = 0; i < relocations.list.size(); i++) {
            const Relocation &relocation = relocations.list[i];
            std::array<uint8_t, 8> name_buf;
            if (relocation.data_offset > 0xFFFFFFu) {
                char name_slice[16];
                int len = std::snprintf(
                    name_slice, sizeof(name_slice), "$R%X",
                    static_cast<unsigned>(relocation.data_offset));
                if (len < 0) return WriteCoffError::WriteFailed;
                uint32_t string_table_offset;
                WriteCoffError err = coff_string_table->put(
                    std::string_view(name_slice, static_cast<size_t>(len)),
                    string_table_offset);
                if (err != WriteCoffError::Ok) return err;
                utils::writeIntLittle<uint32_t>(&name_buf[0], 0);
                utils::writeIntLittle<uint32_t>(&name_buf[4], string_table_offset);
            } else {
                char name_slice[16];
                int len = std::snprintf(
                    name_slice, sizeof(name_slice), "$R%06X",
                    static_cast<unsigned>(relocation.data_offset));
                assert(len == 8);
                std::memcpy(name_buf.data(), name_slice, 8);
            }
            symbols_out[i] = CoffSymbol{
                name_buf,
                relocation.data_offset,
                2,
                0,
                0,
                3,
                0,
            };
        }
        return WriteCoffError::Ok;
    }
};

} // namespace

void Resource::deinit() {
    name_value.deinit();
    type_value.deinit();
    data.clear();
}

bool Resource::is32BitPreface() const {
    if (type_value.tag != res::NameOrOrdinal::Tag::ordinal || type_value.ordinal != 0) return false;
    if (name_value.tag != res::NameOrOrdinal::Tag::ordinal || name_value.ordinal != 0) return false;
    if (data_version != 0) return false;
    if (memory_flags.value != 0) return false;
    if (language.asInt() != 0) return false;
    if (version != 0) return false;
    if (characteristics != 0) return false;
    if (!data.empty()) return false;
    return true;
}

bool Resource::isDlgInclude() const {
    return type_value.tag == res::NameOrOrdinal::Tag::ordinal &&
           type_value.ordinal == static_cast<uint16_t>(res::RT::DLGINCLUDE);
}

ParsedResources ParsedResources::init() {
    return ParsedResources{};
}

void ParsedResources::deinit() {
    for (Resource &resource : list) {
        resource.deinit();
    }
    list.clear();
}

ParseResError parseRes(
    utils::Reader *reader, ParseResOptions options, ParsedResources &out) {
    ParsedResources resources = ParsedResources::init();
    ParseResError err = parseResInto(&resources, reader, options);
    if (err != ParseResError::Ok) {
        resources.deinit();
        return err;
    }
    out = std::move(resources);
    return ParseResError::Ok;
}

ParseResError parseResInto(
    ParsedResources *resources, utils::Reader *reader, ParseResOptions options) {
    uint64_t bytes_remaining = options.max_size;
    {
        ResourceAndSize first_resource_and_size;
        ParseResError err = parseResource(reader, bytes_remaining, first_resource_and_size);
        if (err != ParseResError::Ok) return err;
        if (!first_resource_and_size.resource.is32BitPreface()) {
            first_resource_and_size.resource.deinit();
            return ParseResError::InvalidPreface;
        }
        bytes_remaining -= first_resource_and_size.total_size;
        first_resource_and_size.resource.deinit();
    }

    while (bytes_remaining != 0) {
        ResourceAndSize resource_and_size;
        ParseResError err = parseResource(reader, bytes_remaining, resource_and_size);
        if (err != ParseResError::Ok) return err;
        if (options.skip_zero_data_resources && resource_and_size.resource.data.empty()) {
            resource_and_size.resource.deinit();
        } else if (
            options.skip_dlginclude_resources &&
            resource_and_size.resource.isDlgInclude()) {
            resource_and_size.resource.deinit();
        } else {
            resources->list.push_back(std::move(resource_and_size.resource));
        }
        bytes_remaining -= resource_and_size.total_size;
    }
    return ParseResError::Ok;
}

ParseResError parseResource(
    utils::Reader *reader, uint64_t max_size, ResourceAndSize &out) {
    uint32_t data_size;
    ParseResError err = mapReaderError(reader->takeInt(data_size));
    if (err != ParseResError::Ok) return err;
    uint32_t header_size;
    err = mapReaderError(reader->takeInt(header_size));
    if (err != ParseResError::Ok) return err;
    const uint64_t total_size = static_cast<uint64_t>(header_size) + data_size;
    if (total_size > max_size) return ParseResError::ImpossibleSize;

    const uint32_t remaining_header_len = header_size > 8 ? header_size - 8 : 0;
    const uint8_t *remaining_header_bytes = nullptr;
    err = mapReaderError(reader->takeArray(remaining_header_len, &remaining_header_bytes));
    if (err != ParseResError::Ok) return err;
    std::string_view remaining_header_slice;
    if (remaining_header_len != 0) {
        remaining_header_slice = std::string_view(
            reinterpret_cast<const char *>(remaining_header_bytes), remaining_header_len);
    }
    utils::Reader remaining_header_reader = utils::Reader::fixed(remaining_header_slice);
    res::NameOrOrdinal type_value;
    err = parseNameOrOrdinal(&remaining_header_reader, type_value);
    if (err != ParseResError::Ok) return err;
    res::NameOrOrdinal name_value;
    err = parseNameOrOrdinal(&remaining_header_reader, name_value);
    if (err != ParseResError::Ok) return err;

    const uint8_t padding_after_name =
        numPaddingBytesNeeded(static_cast<uint32_t>(remaining_header_reader.seek));
    err = mapReaderError(remaining_header_reader.discardAll(padding_after_name));
    if (err != ParseResError::Ok) return err;

    assert(remaining_header_reader.seek % 4 == 0);
    uint32_t data_version;
    err = mapReaderError(remaining_header_reader.takeInt(data_version));
    if (err != ParseResError::Ok) return err;
    uint16_t memory_flags_value;
    err = mapReaderError(remaining_header_reader.takeInt(memory_flags_value));
    if (err != ParseResError::Ok) return err;
    uint16_t language_value;
    err = mapReaderError(remaining_header_reader.takeInt(language_value));
    if (err != ParseResError::Ok) return err;
    uint32_t version;
    err = mapReaderError(remaining_header_reader.takeInt(version));
    if (err != ParseResError::Ok) return err;
    uint32_t characteristics;
    err = mapReaderError(remaining_header_reader.takeInt(characteristics));
    if (err != ParseResError::Ok) return err;

    if (remaining_header_reader.seek != remaining_header_reader.end) {
        return ParseResError::HeaderSizeMismatch;
    }

    std::vector<uint8_t> data(data_size);
    if (data_size != 0) {
        err = mapReaderError(reader->readSliceAll(data.data(), data_size));
        if (err != ParseResError::Ok) return err;
    }

    const uint8_t padding_after_data = numPaddingBytesNeeded(data_size);
    err = mapReaderError(reader->discardAll(padding_after_data));
    if (err != ParseResError::Ok) return err;

    out.resource.type_value = std::move(type_value);
    out.resource.name_value = std::move(name_value);
    out.resource.data_version = data_version;
    out.resource.memory_flags.value = memory_flags_value;
    out.resource.language = res::Language::fromInt(language_value);
    out.resource.version = version;
    out.resource.characteristics = characteristics;
    out.resource.data = std::move(data);
    out.total_size =
        static_cast<uint64_t>(header_size) + data_size + padding_after_data;
    return ParseResError::Ok;
}

ParseResError parseNameOrOrdinal(
    utils::Reader *reader, res::NameOrOrdinal &out) {
    uint16_t first_code_unit;
    ParseResError err = mapReaderError(reader->takeInt(first_code_unit));
    if (err != ParseResError::Ok) return err;
    if (first_code_unit == 0xFFFF) {
        uint16_t ordinal_value;
        err = mapReaderError(reader->takeInt(ordinal_value));
        if (err != ParseResError::Ok) return err;
        out = res::NameOrOrdinal(ordinal_value);
        return ParseResError::Ok;
    }
    std::u16string name_buf;
    name_buf.reserve(16);
    uint16_t code_unit = first_code_unit;
    while (code_unit != 0) {
        name_buf.push_back(static_cast<char16_t>(code_unit));
        err = mapReaderError(reader->takeInt(code_unit));
        if (err != ParseResError::Ok) return err;
    }
    out = res::NameOrOrdinal(std::move(name_buf));
    return ParseResError::Ok;
}

WriteCoffError writeCoff(
    utils::Writer *writer, const std::vector<Resource> &resources,
    CoffOptions options, Diagnostics *diagnostics) {
    ResourceTree resource_tree;
    resource_tree.coff_options = options;

    for (size_t i = 0; i < resources.size(); i++) {
        WriteCoffError err = resource_tree.put(resources[i], i);
        if (err != WriteCoffError::Ok) {
            if (diagnostics != nullptr) {
                switch (err) {
                case WriteCoffError::DuplicateResource:
                    diagnostics->tag = Diagnostics::Tag::duplicate_resource;
                    diagnostics->duplicate_resource = i;
                    break;
                case WriteCoffError::ResourceDataTooLong:
                case WriteCoffError::TotalResourceDataTooLong:
                    diagnostics->tag = Diagnostics::Tag::overflow_resource;
                    diagnostics->overflow_resource = i;
                    break;
                default:
                    break;
                }
            }
            return err;
        }
    }

    const ResourceTree::Lengths lengths = resource_tree.dataLengths();
    const uint32_t byte_size_of_relocation = 10;
    const uint32_t relocations_len =
        static_cast<uint32_t>(byte_size_of_relocation * resources.size());
    const uint32_t pointer_to_rsrc01_data = 20 + 40 * 2;
    const uint32_t pointer_to_relocations = pointer_to_rsrc01_data + lengths.rsrc01;
    const uint32_t pointer_to_rsrc02_data = pointer_to_relocations + relocations_len;
    const uint32_t pointer_to_symbol_table = pointer_to_rsrc02_data + lengths.rsrc02;

    const uint32_t number_of_symbols =
        5 + static_cast<uint32_t>(resources.size()) +
        (options.define_external_symbol.has_value() ? 1u : 0u);

    WriteCoffError err = writeU16(writer, static_cast<uint16_t>(options.target));
    if (err != WriteCoffError::Ok) return err;
    err = writeU16(writer, 2);
    if (err != WriteCoffError::Ok) return err;
    err = writeU32(
        writer, static_cast<uint32_t>(static_cast<uint64_t>(options.timestamp)));
    if (err != WriteCoffError::Ok) return err;
    err = writeU32(writer, pointer_to_symbol_table);
    if (err != WriteCoffError::Ok) return err;
    err = writeU32(writer, number_of_symbols);
    if (err != WriteCoffError::Ok) return err;
    err = writeU16(writer, 0);
    if (err != WriteCoffError::Ok) return err;
    err = writeU16(writer, 0x0100);
    if (err != WriteCoffError::Ok) return err;

    const uint32_t section_flags = 0x00000040u | 0x40000000u |
                                   (options.read_only ? 0u : 0x80000000u);

    {
        const char name[8] = {'.', 'r', 's', 'r', 'c', '$', '0', '1'};
        err = writeBytes(writer, name, 8);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, lengths.rsrc01);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, pointer_to_rsrc01_data);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, relocations_len != 0 ? pointer_to_relocations : 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU16(writer, static_cast<uint16_t>(resources.size()));
        if (err != WriteCoffError::Ok) return err;
        err = writeU16(writer, 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, section_flags);
        if (err != WriteCoffError::Ok) return err;
    }

    {
        const char name[8] = {'.', 'r', 's', 'r', 'c', '$', '0', '2'};
        err = writeBytes(writer, name, 8);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, lengths.rsrc02);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, pointer_to_rsrc02_data);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU16(writer, 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU16(writer, 0);
        if (err != WriteCoffError::Ok) return err;
        err = writeU32(writer, section_flags);
        if (err != WriteCoffError::Ok) return err;
    }

    resource_tree.sort();

    StringTable string_table;
    std::vector<CoffSymbol> resource_symbols;
    err = resource_tree.writeCoff(
        writer, resources, lengths, &string_table, resource_symbols);
    if (err != WriteCoffError::Ok) return err;

    {
        CoffSymbol symbol;
        symbol.name = {'@', 'f', 'e', 'a', 't', '.', '0', '0'};
        symbol.value = 0x11;
        symbol.section_number = -1;
        symbol.base_type = 0;
        symbol.complex_type = 0;
        symbol.storage_class = 3;
        symbol.number_of_aux_symbols = 0;
        err = writeSymbol(writer, symbol);
        if (err != WriteCoffError::Ok) return err;
    }

    {
        CoffSymbol symbol;
        const char name[8] = {'.', 'r', 's', 'r', 'c', '$', '0', '1'};
        std::memcpy(symbol.name.data(), name, 8);
        symbol.value = 0;
        symbol.section_number = 1;
        symbol.base_type = 0;
        symbol.complex_type = 0;
        symbol.storage_class = 3;
        symbol.number_of_aux_symbols = 1;
        err = writeSymbol(writer, symbol);
        if (err != WriteCoffError::Ok) return err;
    }
    {
        err = writeSectionDefinition(
            writer, lengths.rsrc01, static_cast<uint16_t>(resources.size()), 0, 0, 0, 0);
        if (err != WriteCoffError::Ok) return err;
    }

    {
        CoffSymbol symbol;
        const char name[8] = {'.', 'r', 's', 'r', 'c', '$', '0', '2'};
        std::memcpy(symbol.name.data(), name, 8);
        symbol.value = 0;
        symbol.section_number = 2;
        symbol.base_type = 0;
        symbol.complex_type = 0;
        symbol.storage_class = 3;
        symbol.number_of_aux_symbols = 1;
        err = writeSymbol(writer, symbol);
        if (err != WriteCoffError::Ok) return err;
    }
    {
        err = writeSectionDefinition(writer, lengths.rsrc02, 0, 0, 0, 0, 0);
        if (err != WriteCoffError::Ok) return err;
    }

    for (const CoffSymbol &symbol : resource_symbols) {
        err = writeSymbol(writer, symbol);
        if (err != WriteCoffError::Ok) return err;
    }

    if (options.define_external_symbol.has_value()) {
        const std::string &external_symbol_name = *options.define_external_symbol;
        std::array<uint8_t, 8> name_bytes;
        if (external_symbol_name.size() > 8) {
            uint32_t string_table_offset;
            err = string_table.put(external_symbol_name, string_table_offset);
            if (err != WriteCoffError::Ok) return err;
            name_bytes.fill(0);
            utils::writeIntLittle<uint32_t>(&name_bytes[4], string_table_offset);
        } else {
            name_bytes.fill(0);
            if (!external_symbol_name.empty()) {
                std::memcpy(
                    name_bytes.data(), external_symbol_name.data(),
                    external_symbol_name.size());
            }
        }
        CoffSymbol symbol;
        symbol.name = name_bytes;
        symbol.value = 0;
        symbol.section_number = -1;
        symbol.base_type = 0;
        symbol.complex_type = 0;
        symbol.storage_class = 2;
        symbol.number_of_aux_symbols = 0;
        err = writeSymbol(writer, symbol);
        if (err != WriteCoffError::Ok) return err;
    }

    err = writeU32(writer, string_table.totalByteLength());
    if (err != WriteCoffError::Ok) return err;
    if (!string_table.bytes.empty()) {
        err = writeBytes(writer, string_table.bytes.data(), string_table.bytes.size());
        if (err != WriteCoffError::Ok) return err;
    }
    return WriteCoffError::Ok;
}

std::string_view description(supported_targets::Arch arch) {
    switch (arch) {
    case supported_targets::Arch::x64:
    case supported_targets::Arch::amd64:
    case supported_targets::Arch::x86_64:
        return "64-bit X86";
    case supported_targets::Arch::x86:
    case supported_targets::Arch::i386:
        return "32-bit X86";
    case supported_targets::Arch::arm:
    case supported_targets::Arch::armnt:
        return "ARM Thumb-2 little endian";
    case supported_targets::Arch::arm64:
    case supported_targets::Arch::aarch64:
        return "ARM64/AArch64 little endian";
    case supported_targets::Arch::arm64ec:
        return "ARM64 \"Emulation Compatible\"";
    case supported_targets::Arch::arm64x:
        return "ARM64 and ARM64EC together";
    case supported_targets::Arch::ia64:
        return "64-bit Intel Itanium";
    case supported_targets::Arch::ebc:
        return "EFI Byte Code";
    }
    return "";
}

std::optional<supported_targets::Arch> fromStringIgnoreCase(std::string_view str) {
    if (str.size() > supported_targets::longest_name) return std::nullopt;
    char lower[7];
    for (size_t i = 0; i < str.size(); i++) {
        lower[i] = utils::asciiToLower(str[i]);
    }
    const std::string_view lowered(lower, str.size());
    static constexpr std::array<std::pair<std::string_view, supported_targets::Arch>, 13> names = {{
        {"x64", supported_targets::Arch::x64},
        {"x86", supported_targets::Arch::x86},
        {"arm", supported_targets::Arch::arm},
        {"arm64", supported_targets::Arch::arm64},
        {"arm64ec", supported_targets::Arch::arm64ec},
        {"arm64x", supported_targets::Arch::arm64x},
        {"ia64", supported_targets::Arch::ia64},
        {"ebc", supported_targets::Arch::ebc},
        {"amd64", supported_targets::Arch::amd64},
        {"i386", supported_targets::Arch::i386},
        {"armnt", supported_targets::Arch::armnt},
        {"x86_64", supported_targets::Arch::x86_64},
        {"aarch64", supported_targets::Arch::aarch64},
    }};
    for (const auto &entry : names) {
        if (entry.first == lowered) return entry.second;
    }
    return std::nullopt;
}

CoffMachine toCoffMachineType(supported_targets::Arch arch) {
    switch (arch) {
    case supported_targets::Arch::x64:
    case supported_targets::Arch::amd64:
    case supported_targets::Arch::x86_64:
        return CoffMachine::AMD64;
    case supported_targets::Arch::x86:
    case supported_targets::Arch::i386:
        return CoffMachine::I386;
    case supported_targets::Arch::arm:
    case supported_targets::Arch::armnt:
        return CoffMachine::ARMNT;
    case supported_targets::Arch::arm64:
    case supported_targets::Arch::aarch64:
        return CoffMachine::ARM64;
    case supported_targets::Arch::arm64ec:
        return CoffMachine::ARM64EC;
    case supported_targets::Arch::arm64x:
        return CoffMachine::ARM64X;
    case supported_targets::Arch::ia64:
        return CoffMachine::IA64;
    case supported_targets::Arch::ebc:
        return CoffMachine::EBC;
    }
    return CoffMachine::UNKNOWN;
}

std::optional<uint16_t> supported_targets::rvaRelocationTypeIndicator(CoffMachine target) {
    switch (target) {
    case CoffMachine::AMD64: return 0x0003;
    case CoffMachine::I386: return 0x0007;
    case CoffMachine::ARMNT: return 0x0002;
    case CoffMachine::ARM64:
    case CoffMachine::ARM64EC:
    case CoffMachine::ARM64X:
        return 0x0002;
    case CoffMachine::IA64: return 0x0010;
    case CoffMachine::EBC: return 0x1;
    default: return std::nullopt;
    }
}

bool supported_targets::isSupported(CoffMachine target) {
    return rvaRelocationTypeIndicator(target).has_value();
}

} // namespace cvtres
} // namespace rc
