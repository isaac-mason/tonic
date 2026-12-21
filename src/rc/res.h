#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "rc/lang.h"
#include "rc/rc.h"
#include "rc/utils.h"

namespace rc {
namespace literals {
struct SourceBytes;
struct StringParseOptions;
}

namespace res {

enum class RT : uint8_t {
    ACCELERATOR = 9,
    ANICURSOR = 21,
    ANIICON = 22,
    BITMAP = 2,
    CURSOR = 1,
    DIALOG = 5,
    DLGINCLUDE = 17,
    DLGINIT = 240,
    FONT = 8,
    FONTDIR = 7,
    GROUP_CURSOR = 1 + 11,
    GROUP_ICON = 3 + 11,
    HTML = 23,
    ICON = 3,
    MANIFEST = 24,
    MENU = 4,
    MESSAGETABLE = 11,
    PLUGPLAY = 19,
    RCDATA = 10,
    STRING = 6,
    TOOLBAR = 241,
    VERSION = 16,
    VXD = 20,
};

std::optional<RT> fromResource(rc::ResourceType resource);

struct MemoryFlags {
    uint16_t value;

    static constexpr uint16_t MOVEABLE = 0x10;
    static constexpr uint16_t SHARED = 0x20;
    static constexpr uint16_t PURE = 0x20;
    static constexpr uint16_t PRELOAD = 0x40;
    static constexpr uint16_t DISCARDABLE = 0x1000;

    static MemoryFlags defaults(std::optional<RT> predefined_resource_type);
    void set(rc::CommonResourceAttributes attribute);
    void setGroup(rc::CommonResourceAttributes attribute, bool implied_shared_or_pure);
};

struct Language {
    uint16_t primary_language_id = lang::LANG_ENGLISH;
    uint16_t sublanguage_id = lang::SUBLANG_ENGLISH_US;

    static constexpr uint16_t default_ = (lang::SUBLANG_ENGLISH_US << 10) | lang::LANG_ENGLISH;

    static Language fromInt(uint16_t int_value);
    uint16_t asInt() const;
    utils::Writer::Error format(utils::Writer *w) const;
};

enum class ControlClass : uint16_t {
    button = 0x80,
    edit = 0x81,
    static_ = 0x82,
    listbox = 0x83,
    scrollbar = 0x84,
    combobox = 0x85,
};

std::optional<ControlClass> fromControl(rc::Control control);
uint32_t getImpliedStyle(rc::Control control);

enum class AllocatorError { Ok, OutOfMemory };

struct FmtResourceType;

struct NameOrOrdinal {
    enum class Tag { name, ordinal };
    Tag tag;
    union {
        std::u16string name;
        uint16_t ordinal;
    };

    NameOrOrdinal();
    NameOrOrdinal(uint16_t value);
    explicit NameOrOrdinal(std::u16string value);
    NameOrOrdinal(const NameOrOrdinal &other);
    NameOrOrdinal(NameOrOrdinal &&other) noexcept;
    NameOrOrdinal &operator=(const NameOrOrdinal &other);
    NameOrOrdinal &operator=(NameOrOrdinal &&other) noexcept;
    ~NameOrOrdinal();

    void deinit();
    size_t byteLen() const;
    utils::Writer::Error write(utils::Writer *writer) const;
    static utils::Writer::Error writeEmpty(utils::Writer *writer);
    static AllocatorError fromString(literals::SourceBytes bytes, NameOrOrdinal &out);
    static AllocatorError nameFromString(literals::SourceBytes bytes, NameOrOrdinal &out);
    static bool maybeOrdinalFromString(literals::SourceBytes bytes, NameOrOrdinal &out);
    static bool maybeNonAsciiOrdinalFromString(literals::SourceBytes bytes, NameOrOrdinal &out);
    std::optional<RT> predefinedResourceType() const;
    utils::Writer::Error format(utils::Writer *w) const;
    FmtResourceType fmtResourceType() const;
};

struct FmtResourceType {
    NameOrOrdinal type_value;

    utils::Writer::Error format(utils::Writer *writer) const;
};

struct AcceleratorModifiers {
    uint8_t value = 0;
    bool explicit_ascii_or_virtkey = false;

    static constexpr uint8_t ASCII = 0;
    static constexpr uint8_t VIRTKEY = 1;
    static constexpr uint8_t NOINVERT = 1 << 1;
    static constexpr uint8_t SHIFT = 1 << 2;
    static constexpr uint8_t CONTROL = 1 << 3;
    static constexpr uint8_t ALT = 1 << 4;
    static constexpr uint8_t last_accelerator_in_table = 1 << 7;

    void apply(rc::AcceleratorTypeAndOptions modifier);
    bool isSet(rc::AcceleratorTypeAndOptions modifier) const;
    void markLast();
};

enum class ParseAcceleratorKeyStringError {
    Ok,
    EmptyAccelerator,
    AcceleratorTooLong,
    InvalidControlCharacter,
    ControlCharacterOutOfRange,
    OutOfMemory,
};

ParseAcceleratorKeyStringError parseAcceleratorKeyString(
    literals::SourceBytes bytes, bool is_virt, literals::StringParseOptions options, uint16_t &out);

struct ForcedOrdinal {
    static uint16_t fromBytes(literals::SourceBytes bytes);
    static uint16_t fromUtf16Le(std::u16string_view utf16);
};

struct FixedFileInfo {
    struct Version {
        std::array<uint16_t, 4> parts = {0, 0, 0, 0};

        uint32_t mostSignificantCombinedParts() const;
        uint32_t leastSignificantCombinedParts() const;
    };

    Version file_version = {};
    Version product_version = {};
    uint32_t file_flags_mask = 0;
    uint32_t file_flags = 0;
    uint32_t file_os = 0;
    uint32_t file_type = 0;
    uint32_t file_subtype = 0;
    Version file_date = {};

    static constexpr uint32_t signature = 0xFEEF04BD;
    static constexpr uint32_t version = 0x00010000;
    static constexpr uint32_t byte_len = 0x34;
    static constexpr std::u16string_view key = u"VS_VERSION_INFO";

    utils::Writer::Error write(utils::Writer *writer) const;
};

struct VersionNode {
    static constexpr uint16_t type_string = 1;
    static constexpr uint16_t type_binary = 0;
};

struct MenuItemFlags {
    uint16_t value = 0;

    void apply(rc::MenuItemOption option);
    bool isSet(rc::MenuItemOption option) const;
    void markLast();
};

struct MF {
    static constexpr uint32_t GRAYED = 0x00000001;
    static constexpr uint32_t DISABLED = 0x00000002;
    static constexpr uint32_t CHECKED = 0x00000008;
    static constexpr uint32_t POPUP = 0x00000010;
    static constexpr uint32_t MENUBARBREAK = 0x00000020;
    static constexpr uint32_t MENUBREAK = 0x00000040;
    static constexpr uint32_t HELP = 0x00004000;
    static constexpr uint32_t END = 0x00000080;
};

struct WS {
    static constexpr uint32_t OVERLAPPED = 0x00000000;
    static constexpr uint32_t POPUP = 0x80000000;
    static constexpr uint32_t CHILD = 0x40000000;
    static constexpr uint32_t MINIMIZE = 0x20000000;
    static constexpr uint32_t VISIBLE = 0x10000000;
    static constexpr uint32_t DISABLED = 0x08000000;
    static constexpr uint32_t CLIPSIBLINGS = 0x04000000;
    static constexpr uint32_t CLIPCHILDREN = 0x02000000;
    static constexpr uint32_t MAXIMIZE = 0x01000000;
    static constexpr uint32_t CAPTION = 0x00800000 | 0x00400000;
    static constexpr uint32_t BORDER = 0x00800000;
    static constexpr uint32_t DLGFRAME = 0x00400000;
    static constexpr uint32_t VSCROLL = 0x00200000;
    static constexpr uint32_t HSCROLL = 0x00100000;
    static constexpr uint32_t SYSMENU = 0x00080000;
    static constexpr uint32_t THICKFRAME = 0x00040000;
    static constexpr uint32_t GROUP = 0x00020000;
    static constexpr uint32_t TABSTOP = 0x00010000;
    static constexpr uint32_t MINIMIZEBOX = 0x00020000;
    static constexpr uint32_t MAXIMIZEBOX = 0x00010000;
    static constexpr uint32_t TILED = 0x00000000;
    static constexpr uint32_t ICONIC = 0x20000000;
    static constexpr uint32_t SIZEBOX = 0x00040000;
    static constexpr uint32_t TILEDWINDOW = 0x00CF0000;
    static constexpr uint32_t OVERLAPPEDWINDOW = 0x00CF0000;
    static constexpr uint32_t POPUPWINDOW = 0x80880000;
    static constexpr uint32_t CHILDWINDOW = 0x40000000;
};

struct DS {
    static constexpr uint32_t SETFONT = 0x40;
};

struct BS {
    static constexpr uint32_t PUSHBUTTON = 0x00000000;
    static constexpr uint32_t DEFPUSHBUTTON = 0x00000001;
    static constexpr uint32_t CHECKBOX = 0x00000002;
    static constexpr uint32_t AUTOCHECKBOX = 0x00000003;
    static constexpr uint32_t RADIOBUTTON = 0x00000004;
    static constexpr uint32_t _3STATE = 0x00000005;
    static constexpr uint32_t AUTO3STATE = 0x00000006;
    static constexpr uint32_t GROUPBOX = 0x00000007;
    static constexpr uint32_t USERBUTTON = 0x00000008;
    static constexpr uint32_t AUTORADIOBUTTON = 0x00000009;
    static constexpr uint32_t PUSHBOX = 0x0000000A;
    static constexpr uint32_t OWNERDRAW = 0x0000000B;
    static constexpr uint32_t TYPEMASK = 0x0000000F;
    static constexpr uint32_t LEFTTEXT = 0x00000020;
};

struct SS {
    static constexpr uint32_t LEFT = 0x00000000;
    static constexpr uint32_t CENTER = 0x00000001;
    static constexpr uint32_t RIGHT = 0x00000002;
    static constexpr uint32_t ICON = 0x00000003;
};

struct LBS {
    static constexpr uint32_t NOTIFY = 0x0001;
};

} // namespace res
} // namespace rc
