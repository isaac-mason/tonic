#include "rc/res.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "rc/code_pages.h"
#include "rc/errors.h"
#include "rc/literals.h"
#include "rc/windows1252.h"

namespace rc {
namespace lang {

struct LanguageIdFieldName {
    std::string_view name;
    LanguageId id;
};
extern const LanguageIdFieldName language_id_field_names[];
extern const size_t language_id_field_name_count;

} // namespace lang

namespace res {

namespace {

/// Reproduces res.NameOrOrdinal.formatResourceType's std.enums.tagName(RT, ...) lookup.
std::optional<const char *> predefinedResourceTypeName(uint16_t ordinal) {
    switch (static_cast<RT>(ordinal)) {
    case RT::ACCELERATOR: return "ACCELERATOR";
    case RT::ANICURSOR: return "ANICURSOR";
    case RT::ANIICON: return "ANIICON";
    case RT::BITMAP: return "BITMAP";
    case RT::CURSOR: return "CURSOR";
    case RT::DIALOG: return "DIALOG";
    case RT::DLGINCLUDE: return "DLGINCLUDE";
    case RT::DLGINIT: return "DLGINIT";
    case RT::FONT: return "FONT";
    case RT::FONTDIR: return "FONTDIR";
    case RT::GROUP_CURSOR: return "GROUP_CURSOR";
    case RT::GROUP_ICON: return "GROUP_ICON";
    case RT::HTML: return "HTML";
    case RT::ICON: return "ICON";
    case RT::MANIFEST: return "MANIFEST";
    case RT::MENU: return "MENU";
    case RT::MESSAGETABLE: return "MESSAGETABLE";
    case RT::PLUGPLAY: return "PLUGPLAY";
    case RT::RCDATA: return "RCDATA";
    case RT::STRING: return "STRING";
    case RT::TOOLBAR: return "TOOLBAR";
    case RT::VERSION: return "VERSION";
    case RT::VXD: return "VXD";
    }
    return std::nullopt;
}

/// Reproduces std.unicode.fmtUtf16Le.
utils::Writer::Error formatUtf16Le(std::u16string_view utf16, utils::Writer *writer) {
    std::string out;
    size_t i = 0;
    while (i < utf16.size()) {
        uint16_t cu = static_cast<uint16_t>(utf16[i]);
        uint32_t codepoint;
        if (cu >= 0xD800 && cu <= 0xDBFF) {
            if (i + 1 < utf16.size()) {
                uint16_t lo = static_cast<uint16_t>(utf16[i + 1]);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    codepoint = 0x10000 + ((static_cast<uint32_t>(cu) - 0xD800) << 10) +
                                (static_cast<uint32_t>(lo) - 0xDC00);
                    i += 2;
                } else {
                    codepoint = 0xFFFD;
                    i += 1;
                }
            } else {
                codepoint = 0xFFFD;
                i += 1;
            }
        } else if (cu >= 0xDC00 && cu <= 0xDFFF) {
            codepoint = 0xFFFD;
            i += 1;
        } else {
            codepoint = cu;
            i += 1;
        }
        uint8_t bytes[4];
        std::optional<uint8_t> len = utils::utf8Encode(codepoint, bytes);
        if (!len.has_value()) len = utils::utf8Encode(0xFFFD, bytes);
        out.append(reinterpret_cast<const char *>(bytes), *len);
    }
    return writer->writeAll(out);
}

/// Reproduces res.NameOrOrdinal.formatResourceType.
utils::Writer::Error formatResourceType(const NameOrOrdinal &self, utils::Writer *writer) {
    switch (self.tag) {
    case NameOrOrdinal::Tag::name:
        return formatUtf16Le(self.name, writer);
    case NameOrOrdinal::Tag::ordinal: {
        std::optional<const char *> predefined_type_name = predefinedResourceTypeName(self.ordinal);
        if (predefined_type_name.has_value()) {
            return writer->writeAll(*predefined_type_name);
        }
        char buf[16];
        int len = std::snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(self.ordinal));
        if (len < 0) return utils::Writer::Error::WriteFailed;
        return writer->writeAll(std::string_view(buf, static_cast<size_t>(len)));
    }
    }
    return utils::Writer::Error::WriteFailed;
}

/// Reproduces AcceleratorModifiers.modifierValue.
uint8_t modifierValue(rc::AcceleratorTypeAndOptions modifier) {
    switch (modifier) {
    case rc::AcceleratorTypeAndOptions::ascii: return AcceleratorModifiers::ASCII;
    case rc::AcceleratorTypeAndOptions::virtkey: return AcceleratorModifiers::VIRTKEY;
    case rc::AcceleratorTypeAndOptions::noinvert: return AcceleratorModifiers::NOINVERT;
    case rc::AcceleratorTypeAndOptions::shift: return AcceleratorModifiers::SHIFT;
    case rc::AcceleratorTypeAndOptions::control: return AcceleratorModifiers::CONTROL;
    case rc::AcceleratorTypeAndOptions::alt: return AcceleratorModifiers::ALT;
    }
    return 0;
}

struct AcceleratorKeyCodepointTranslator {
    literals::StringType string_type;
    code_pages::SupportedCodePage output_code_page;

    std::optional<uint32_t> translate(
        std::optional<literals::IterativeStringParser::ParsedCodepoint> maybe_parsed) const {
        if (!maybe_parsed.has_value()) return std::nullopt;
        const literals::IterativeStringParser::ParsedCodepoint &parsed = *maybe_parsed;
        if (parsed.codepoint == code_pages::Codepoint::invalid) return 0xFFFD;
        if (parsed.from_escaped_integer) {
            switch (string_type) {
            case literals::StringType::ascii: {
                const uint8_t truncated = static_cast<uint8_t>(parsed.codepoint);
                switch (output_code_page) {
                case code_pages::SupportedCodePage::utf8:
                    if (truncated <= 0x7F) return truncated;
                    return 0xFFFD;
                case code_pages::SupportedCodePage::windows1252:
                    return windows1252::toCodepoint(truncated);
                }
                break;
            }
            case literals::StringType::wide: {
                const uint16_t truncated = static_cast<uint16_t>(parsed.codepoint);
                return truncated;
            }
            }
        }
        if (parsed.escaped_surrogate_pair) {
            const uint32_t low = (parsed.codepoint & 0x3FF) + 0xDC00;
            return low;
        }
        return parsed.codepoint;
    }
};

/// Reproduces MenuItemFlags.optionValue.
uint16_t optionValue(rc::MenuItemOption option) {
    switch (option) {
    case rc::MenuItemOption::checked: return static_cast<uint16_t>(MF::CHECKED);
    case rc::MenuItemOption::grayed: return static_cast<uint16_t>(MF::GRAYED);
    case rc::MenuItemOption::help: return static_cast<uint16_t>(MF::HELP);
    case rc::MenuItemOption::inactive: return static_cast<uint16_t>(MF::DISABLED);
    case rc::MenuItemOption::menubarbreak: return static_cast<uint16_t>(MF::MENUBARBREAK);
    case rc::MenuItemOption::menubreak: return static_cast<uint16_t>(MF::MENUBREAK);
    }
    return 0;
}

} // namespace

std::optional<RT> fromResource(rc::ResourceType resource) {
    switch (resource) {
    case rc::ResourceType::accelerators: return RT::ACCELERATOR;
    case rc::ResourceType::bitmap: return RT::BITMAP;
    case rc::ResourceType::cursor: return RT::GROUP_CURSOR;
    case rc::ResourceType::dialog: return RT::DIALOG;
    case rc::ResourceType::dialogex: return RT::DIALOG;
    case rc::ResourceType::dlginclude: return RT::DLGINCLUDE;
    case rc::ResourceType::dlginit: return RT::DLGINIT;
    case rc::ResourceType::font: return RT::FONT;
    case rc::ResourceType::html: return RT::HTML;
    case rc::ResourceType::icon: return RT::GROUP_ICON;
    case rc::ResourceType::menu: return RT::MENU;
    case rc::ResourceType::menuex: return RT::MENU;
    case rc::ResourceType::messagetable: return RT::MESSAGETABLE;
    case rc::ResourceType::plugplay: return RT::PLUGPLAY;
    case rc::ResourceType::rcdata: return RT::RCDATA;
    case rc::ResourceType::stringtable: assert(false); return std::nullopt;
    case rc::ResourceType::toolbar: return RT::TOOLBAR;
    case rc::ResourceType::user_defined: return std::nullopt;
    case rc::ResourceType::versioninfo: return RT::VERSION;
    case rc::ResourceType::vxd: return RT::VXD;
    case rc::ResourceType::cursor_num: return RT::CURSOR;
    case rc::ResourceType::icon_num: return RT::ICON;
    case rc::ResourceType::string_num: return RT::STRING;
    case rc::ResourceType::anicursor_num: return RT::ANICURSOR;
    case rc::ResourceType::aniicon_num: return RT::ANIICON;
    case rc::ResourceType::fontdir_num: return RT::FONTDIR;
    case rc::ResourceType::manifest_num: return RT::MANIFEST;
    }
    return std::nullopt;
}

MemoryFlags MemoryFlags::defaults(std::optional<RT> predefined_resource_type) {
    if (!predefined_resource_type.has_value()) {
        return MemoryFlags{static_cast<uint16_t>(MOVEABLE | SHARED)};
    }
    switch (*predefined_resource_type) {
    case RT::RCDATA:
    case RT::BITMAP:
    case RT::HTML:
    case RT::MANIFEST:
    case RT::ACCELERATOR:
    case RT::VERSION:
    case RT::MESSAGETABLE:
    case RT::DLGINIT:
    case RT::TOOLBAR:
    case RT::PLUGPLAY:
    case RT::VXD:
        return MemoryFlags{static_cast<uint16_t>(MOVEABLE | SHARED)};
    case RT::GROUP_ICON:
    case RT::GROUP_CURSOR:
    case RT::STRING:
    case RT::FONT:
    case RT::DIALOG:
    case RT::MENU:
    case RT::DLGINCLUDE:
        return MemoryFlags{static_cast<uint16_t>(MOVEABLE | SHARED | DISCARDABLE)};
    case RT::ICON:
    case RT::CURSOR:
    case RT::ANIICON:
    case RT::ANICURSOR:
        return MemoryFlags{static_cast<uint16_t>(MOVEABLE | DISCARDABLE)};
    case RT::FONTDIR:
        return MemoryFlags{static_cast<uint16_t>(MOVEABLE | PRELOAD)};
    default:
        return MemoryFlags{static_cast<uint16_t>(MOVEABLE | SHARED)};
    }
}

void MemoryFlags::set(rc::CommonResourceAttributes attribute) {
    switch (attribute) {
    case rc::CommonResourceAttributes::preload: value |= PRELOAD; break;
    case rc::CommonResourceAttributes::loadoncall: value &= static_cast<uint16_t>(~PRELOAD); break;
    case rc::CommonResourceAttributes::moveable: value |= MOVEABLE; break;
    case rc::CommonResourceAttributes::fixed:
        value &= static_cast<uint16_t>(~(MOVEABLE | DISCARDABLE));
        break;
    case rc::CommonResourceAttributes::shared: value |= SHARED; break;
    case rc::CommonResourceAttributes::nonshared:
        value &= static_cast<uint16_t>(~(SHARED | DISCARDABLE));
        break;
    case rc::CommonResourceAttributes::pure: value |= PURE; break;
    case rc::CommonResourceAttributes::impure:
        value &= static_cast<uint16_t>(~(PURE | DISCARDABLE));
        break;
    case rc::CommonResourceAttributes::discardable:
        value |= static_cast<uint16_t>(DISCARDABLE | MOVEABLE | PURE);
        break;
    }
}

void MemoryFlags::setGroup(
    rc::CommonResourceAttributes attribute, bool implied_shared_or_pure) {
    switch (attribute) {
    case rc::CommonResourceAttributes::preload:
        value |= PRELOAD;
        if (implied_shared_or_pure) value &= static_cast<uint16_t>(~SHARED);
        break;
    case rc::CommonResourceAttributes::loadoncall:
        value &= static_cast<uint16_t>(~PRELOAD);
        if (implied_shared_or_pure) value |= SHARED;
        break;
    default:
        set(attribute);
        break;
    }
}

Language Language::fromInt(uint16_t int_value) {
    Language language;
    language.primary_language_id = static_cast<uint16_t>(int_value & 0x3FF);
    language.sublanguage_id = static_cast<uint16_t>((int_value >> 10) & 0x3F);
    return language;
}

uint16_t Language::asInt() const {
    return static_cast<uint16_t>((sublanguage_id << 10) | primary_language_id);
}

utils::Writer::Error Language::format(utils::Writer *w) const {
    const uint16_t language_id = asInt();
    std::string_view language_name;
    bool found = false;
    for (size_t i = 0; i < lang::language_id_field_name_count; i++) {
        if (static_cast<uint16_t>(lang::language_id_field_names[i].id) == language_id) {
            language_name = lang::language_id_field_names[i].name;
            found = true;
            break;
        }
    }
    if (!found) {
        if (language_id == lang::LOCALE_CUSTOM_UNSPECIFIED) {
            language_name = "LOCALE_CUSTOM_UNSPECIFIED";
        } else {
            language_name = "<UNKNOWN>";
        }
    }
    char buf[256];
    int len = std::snprintf(
        buf, sizeof(buf), "%.*s (0x%X)", static_cast<int>(language_name.size()),
        language_name.data(), static_cast<unsigned>(language_id));
    if (len < 0 || static_cast<size_t>(len) >= sizeof(buf)) {
        return utils::Writer::Error::WriteFailed;
    }
    return w->writeAll(std::string_view(buf, static_cast<size_t>(len)));
}

std::optional<ControlClass> fromControl(rc::Control control) {
    switch (control) {
    case rc::Control::auto3state:
    case rc::Control::autocheckbox:
    case rc::Control::autoradiobutton:
    case rc::Control::checkbox:
    case rc::Control::defpushbutton:
    case rc::Control::groupbox:
    case rc::Control::pushbox:
    case rc::Control::pushbutton:
    case rc::Control::radiobutton:
    case rc::Control::state3:
    case rc::Control::userbutton:
        return ControlClass::button;
    case rc::Control::combobox: return ControlClass::combobox;
    case rc::Control::control: return std::nullopt;
    case rc::Control::ctext:
    case rc::Control::icon:
    case rc::Control::ltext:
    case rc::Control::rtext:
        return ControlClass::static_;
    case rc::Control::edittext:
    case rc::Control::hedit:
    case rc::Control::iedit:
        return ControlClass::edit;
    case rc::Control::listbox: return ControlClass::listbox;
    case rc::Control::scrollbar: return ControlClass::scrollbar;
    }
    return std::nullopt;
}

uint32_t getImpliedStyle(rc::Control control) {
    uint32_t style = WS::CHILD | WS::VISIBLE;
    switch (control) {
    case rc::Control::auto3state:
        style |= BS::AUTO3STATE | WS::TABSTOP;
        break;
    case rc::Control::autocheckbox:
        style |= BS::AUTOCHECKBOX | WS::TABSTOP;
        break;
    case rc::Control::autoradiobutton:
        style |= BS::AUTORADIOBUTTON;
        break;
    case rc::Control::checkbox:
        style |= BS::CHECKBOX | WS::TABSTOP;
        break;
    case rc::Control::combobox: break;
    case rc::Control::control: break;
    case rc::Control::ctext:
        style |= SS::CENTER | WS::GROUP;
        break;
    case rc::Control::defpushbutton:
        style |= BS::DEFPUSHBUTTON | WS::TABSTOP;
        break;
    case rc::Control::edittext:
    case rc::Control::hedit:
    case rc::Control::iedit:
        style |= WS::TABSTOP | WS::BORDER;
        break;
    case rc::Control::groupbox:
        style |= BS::GROUPBOX;
        break;
    case rc::Control::icon:
        style |= SS::ICON;
        break;
    case rc::Control::listbox:
        style |= LBS::NOTIFY | WS::BORDER;
        break;
    case rc::Control::ltext:
        style |= WS::GROUP;
        break;
    case rc::Control::pushbox:
        style |= BS::PUSHBOX | WS::TABSTOP;
        break;
    case rc::Control::pushbutton:
        style |= WS::TABSTOP;
        break;
    case rc::Control::radiobutton:
        style |= BS::RADIOBUTTON;
        break;
    case rc::Control::rtext:
        style |= SS::RIGHT | WS::GROUP;
        break;
    case rc::Control::scrollbar: break;
    case rc::Control::state3:
        style |= BS::_3STATE | WS::TABSTOP;
        break;
    case rc::Control::userbutton:
        style |= BS::USERBUTTON | WS::TABSTOP;
        break;
    }
    return style;
}

NameOrOrdinal::NameOrOrdinal() : tag(Tag::ordinal), ordinal(0) {}

NameOrOrdinal::NameOrOrdinal(uint16_t value) : tag(Tag::ordinal), ordinal(value) {}

NameOrOrdinal::NameOrOrdinal(std::u16string value) : tag(Tag::name) {
    new (&name) std::u16string(std::move(value));
}

NameOrOrdinal::NameOrOrdinal(const NameOrOrdinal &other) : tag(other.tag) {
    if (tag == Tag::name) {
        new (&name) std::u16string(other.name);
    } else {
        ordinal = other.ordinal;
    }
}

NameOrOrdinal::NameOrOrdinal(NameOrOrdinal &&other) noexcept : tag(other.tag) {
    if (tag == Tag::name) {
        new (&name) std::u16string(std::move(other.name));
    } else {
        ordinal = other.ordinal;
    }
}

NameOrOrdinal &NameOrOrdinal::operator=(const NameOrOrdinal &other) {
    if (this == &other) return *this;
    if (tag == Tag::name) name.~basic_string();
    tag = other.tag;
    if (tag == Tag::name) {
        new (&name) std::u16string(other.name);
    } else {
        ordinal = other.ordinal;
    }
    return *this;
}

NameOrOrdinal &NameOrOrdinal::operator=(NameOrOrdinal &&other) noexcept {
    if (this == &other) return *this;
    if (tag == Tag::name) name.~basic_string();
    tag = other.tag;
    if (tag == Tag::name) {
        new (&name) std::u16string(std::move(other.name));
    } else {
        ordinal = other.ordinal;
    }
    return *this;
}

NameOrOrdinal::~NameOrOrdinal() {
    if (tag == Tag::name) name.~basic_string();
}

void NameOrOrdinal::deinit() {
    if (tag == Tag::name) {
        name.~basic_string();
        tag = Tag::ordinal;
        ordinal = 0;
    }
}

size_t NameOrOrdinal::byteLen() const {
    switch (tag) {
    case Tag::name: return (name.size() + 1) * sizeof(uint16_t);
    case Tag::ordinal: return 4;
    }
    return 0;
}

utils::Writer::Error NameOrOrdinal::write(utils::Writer *writer) const {
    switch (tag) {
    case Tag::name: {
        for (char16_t unit : name) {
            utils::Writer::Error err = writer->writeInt<uint16_t>(static_cast<uint16_t>(unit));
            if (err != utils::Writer::Error::Ok) return err;
        }
        return writer->writeInt<uint16_t>(0);
    }
    case Tag::ordinal: {
        utils::Writer::Error err = writer->writeInt<uint16_t>(0xffff);
        if (err != utils::Writer::Error::Ok) return err;
        return writer->writeInt<uint16_t>(ordinal);
    }
    }
    return utils::Writer::Error::WriteFailed;
}

utils::Writer::Error NameOrOrdinal::writeEmpty(utils::Writer *writer) {
    return writer->writeInt<uint16_t>(0);
}

AllocatorError NameOrOrdinal::fromString(literals::SourceBytes bytes, NameOrOrdinal &out) {
    if (maybeOrdinalFromString(bytes, out)) {
        return AllocatorError::Ok;
    }
    return nameFromString(bytes, out);
}

AllocatorError NameOrOrdinal::nameFromString(literals::SourceBytes bytes, NameOrOrdinal &out) {
    std::u16string buf;
    buf.reserve(bytes.slice.size() < 257 ? bytes.slice.size() : 257);

    size_t i = 0;
    while (std::optional<code_pages::Codepoint> codepoint =
               code_pages::codepointAt(bytes.code_page, i, bytes.slice)) {
        i += codepoint->byte_len;
        if (buf.size() == 256) break;

        const uint32_t c = codepoint->value;
        if (c == code_pages::Codepoint::invalid) {
            buf.push_back(static_cast<char16_t>(0xFFFD));
        } else if (c < 0x7F) {
            char upper = static_cast<char>(c);
            if (upper >= 'a' && upper <= 'z') upper = static_cast<char>(upper - 'a' + 'A');
            buf.push_back(static_cast<char16_t>(static_cast<uint8_t>(upper)));
        } else if (c < 0x10000) {
            buf.push_back(static_cast<char16_t>(c));
        } else {
            const uint16_t high =
                static_cast<uint16_t>(((c - 0x10000) >> 10) + 0xD800);
            buf.push_back(static_cast<char16_t>(high));

            if (buf.size() == 256) break;

            const uint16_t low = static_cast<uint16_t>((c & 0x3FF) + 0xDC00);
            buf.push_back(static_cast<char16_t>(low));
        }
    }

    out.deinit();
    out.tag = Tag::name;
    new (&out.name) std::u16string(std::move(buf));
    return AllocatorError::Ok;
}

bool NameOrOrdinal::maybeOrdinalFromString(literals::SourceBytes bytes, NameOrOrdinal &out) {
    std::string_view buf = bytes.slice;
    uint8_t radix = 10;
    if (buf.size() > 2 && buf[0] == '0') {
        switch (buf[1]) {
        case '0': case '1': case '2': case '3': case '4':
        case '5': case '6': case '7': case '8': case '9':
            break;
        case 'x':
        case 'X':
            radix = 16;
            buf = buf.substr(2);
            if (buf.size() > 4) buf = buf.substr(0, 4);
            break;
        default:
            return false;
        }
    }

    size_t i = 0;
    uint16_t result = 0;
    while (std::optional<code_pages::Codepoint> codepoint =
               code_pages::codepointAt(bytes.code_page, i, buf)) {
        i += codepoint->byte_len;
        const uint32_t c = codepoint->value;
        uint8_t digit;
        if (c <= 0x7F) {
            std::optional<uint8_t> digit_opt =
                utils::charToDigit(static_cast<char>(c), radix);
            if (!digit_opt.has_value()) {
                if (radix == 10) return false;
                break;
            }
            digit = *digit_opt;
        } else {
            if (radix == 10) return false;
            break;
        }

        if (result != 0) {
            result = static_cast<uint16_t>(static_cast<uint32_t>(result) * radix);
        }
        result = static_cast<uint16_t>(result + digit);
    }

    if (result == 0) return false;
    out.tag = Tag::ordinal;
    out.ordinal = result;
    return true;
}

bool NameOrOrdinal::maybeNonAsciiOrdinalFromString(
    literals::SourceBytes bytes, NameOrOrdinal &out) {
    const std::string_view buf = bytes.slice;
    const uint8_t radix = 10;
    if (buf.size() > 2 && buf[0] == '0') {
        switch (buf[1]) {
        case 'x':
        case 'X':
            return false;
        default:
            break;
        }
    }

    size_t i = 0;
    uint16_t result = 0;
    while (std::optional<code_pages::Codepoint> codepoint =
               code_pages::codepointAt(bytes.code_page, i, buf)) {
        i += codepoint->byte_len;
        const uint32_t c = codepoint->value;
        const bool is_digit =
            (c >= '0' && c <= '9') || utils::isNonAsciiDigit(c);
        if (!is_digit) return false;
        const uint16_t digit = static_cast<uint16_t>(c - '0');

        if (result != 0) {
            result = static_cast<uint16_t>(static_cast<uint32_t>(result) * radix);
        }
        result = static_cast<uint16_t>(result + digit);
    }

    if (result == 0) return false;
    out.tag = Tag::ordinal;
    out.ordinal = result;
    return true;
}

std::optional<RT> NameOrOrdinal::predefinedResourceType() const {
    switch (tag) {
    case Tag::ordinal: {
        const uint16_t value = ordinal;
        if (value >= 256) return std::nullopt;
        switch (static_cast<RT>(value)) {
        case RT::ACCELERATOR:
        case RT::ANICURSOR:
        case RT::ANIICON:
        case RT::BITMAP:
        case RT::CURSOR:
        case RT::DIALOG:
        case RT::DLGINCLUDE:
        case RT::DLGINIT:
        case RT::FONT:
        case RT::FONTDIR:
        case RT::GROUP_CURSOR:
        case RT::GROUP_ICON:
        case RT::HTML:
        case RT::ICON:
        case RT::MANIFEST:
        case RT::MENU:
        case RT::MESSAGETABLE:
        case RT::PLUGPLAY:
        case RT::RCDATA:
        case RT::STRING:
        case RT::TOOLBAR:
        case RT::VERSION:
        case RT::VXD:
            return static_cast<RT>(value);
        }
        return std::nullopt;
    }
    case Tag::name: return std::nullopt;
    }
    return std::nullopt;
}

utils::Writer::Error NameOrOrdinal::format(utils::Writer *w) const {
    switch (tag) {
    case Tag::name: return formatUtf16Le(name, w);
    case Tag::ordinal: {
        char buf[16];
        int len = std::snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(ordinal));
        if (len < 0) return utils::Writer::Error::WriteFailed;
        return w->writeAll(std::string_view(buf, static_cast<size_t>(len)));
    }
    }
    return utils::Writer::Error::WriteFailed;
}

FmtResourceType NameOrOrdinal::fmtResourceType() const {
    return FmtResourceType{*this};
}

utils::Writer::Error FmtResourceType::format(utils::Writer *writer) const {
    return formatResourceType(type_value, writer);
}

void AcceleratorModifiers::apply(rc::AcceleratorTypeAndOptions modifier) {
    if (modifier == rc::AcceleratorTypeAndOptions::ascii ||
        modifier == rc::AcceleratorTypeAndOptions::virtkey) {
        explicit_ascii_or_virtkey = true;
    }
    value = static_cast<uint8_t>(value | modifierValue(modifier));
}

bool AcceleratorModifiers::isSet(rc::AcceleratorTypeAndOptions modifier) const {
    if (modifier == rc::AcceleratorTypeAndOptions::ascii) {
        return (value & modifierValue(rc::AcceleratorTypeAndOptions::virtkey)) == 0;
    }
    return (value & modifierValue(modifier)) != 0;
}

void AcceleratorModifiers::markLast() {
    value = static_cast<uint8_t>(value | last_accelerator_in_table);
}

ParseAcceleratorKeyStringError parseAcceleratorKeyString(
    literals::SourceBytes bytes, bool is_virt, literals::StringParseOptions options,
    uint16_t &out) {
    if (bytes.slice.size() == 0) {
        return ParseAcceleratorKeyStringError::EmptyAccelerator;
    }

    literals::IterativeStringParser parser = literals::IterativeStringParser::init(bytes, options);
    AcceleratorKeyCodepointTranslator translator{
        parser.declared_string_type,
        options.output_code_page,
    };

    std::optional<literals::IterativeStringParser::ParsedCodepoint> parsed;
    literals::AllocatorError alloc_err = parser.next(parsed);
    if (alloc_err != literals::AllocatorError::Ok) {
        return ParseAcceleratorKeyStringError::OutOfMemory;
    }
    std::optional<uint32_t> first_codepoint = translator.translate(parsed);
    if (!first_codepoint.has_value()) return ParseAcceleratorKeyStringError::EmptyAccelerator;
    if (*first_codepoint == 0) return ParseAcceleratorKeyStringError::EmptyAccelerator;

    if (*first_codepoint == '^') {
        if (is_virt && options.diagnostics.has_value()) {
            errors::ErrorDetails details{};
            details.err =
                errors::ErrorDetails::Error::ascii_character_not_equivalent_to_virtual_key_code;
            details.type = errors::ErrorDetails::Type::warning;
            details.code_page = bytes.code_page;
            details.token = options.diagnostics->token;
            errors::AllocatorError append_err =
                options.diagnostics->diagnostics->append(details);
            if (append_err != errors::AllocatorError::Ok) {
                return ParseAcceleratorKeyStringError::OutOfMemory;
            }
        }

        alloc_err = parser.next(parsed);
        if (alloc_err != literals::AllocatorError::Ok) {
            return ParseAcceleratorKeyStringError::OutOfMemory;
        }
        std::optional<uint32_t> c = translator.translate(parsed);
        if (!c.has_value()) return ParseAcceleratorKeyStringError::InvalidControlCharacter;

        alloc_err = parser.next(parsed);
        if (alloc_err != literals::AllocatorError::Ok) {
            return ParseAcceleratorKeyStringError::OutOfMemory;
        }
        std::optional<uint32_t> third_codepoint = translator.translate(parsed);
        if (third_codepoint.has_value() && *third_codepoint != 0) {
            return ParseAcceleratorKeyStringError::InvalidControlCharacter;
        }

        switch (*c) {
        case '^': return out = '^', ParseAcceleratorKeyStringError::Ok;
        case 'a': case 'b': case 'c': case 'd': case 'e': case 'f': case 'g':
        case 'h': case 'i': case 'j': case 'k': case 'l': case 'm': case 'n':
        case 'o': case 'p': case 'q': case 'r': case 's': case 't': case 'u':
        case 'v': case 'w': case 'x': case 'y': case 'z':
        case 'A': case 'B': case 'C': case 'D': case 'E': case 'F': case 'G':
        case 'H': case 'I': case 'J': case 'K': case 'L': case 'M': case 'N':
        case 'O': case 'P': case 'Q': case 'R': case 'S': case 'T': case 'U':
        case 'V': case 'W': case 'X': case 'Y': case 'Z': {
            char upper = static_cast<char>(*c);
            if (upper >= 'a' && upper <= 'z') upper = static_cast<char>(upper - 'a' + 'A');
            out = static_cast<uint16_t>(static_cast<uint8_t>(upper) - 0x40);
            return ParseAcceleratorKeyStringError::Ok;
        }
        default: return ParseAcceleratorKeyStringError::ControlCharacterOutOfRange;
        }
    }

    alloc_err = parser.next(parsed);
    if (alloc_err != literals::AllocatorError::Ok) {
        return ParseAcceleratorKeyStringError::OutOfMemory;
    }
    std::optional<uint32_t> second_codepoint = translator.translate(parsed);

    uint32_t result;
    if (*first_codepoint >= 0x10000) {
        if (second_codepoint.has_value() && *second_codepoint != 0) {
            return ParseAcceleratorKeyStringError::AcceleratorTooLong;
        }
        const uint16_t low = static_cast<uint16_t>((*first_codepoint & 0x3FF) + 0xDC00);
        const uint32_t extra = (*first_codepoint - 0x10000) / 0x400;
        result = low + extra * 0x100;
    } else {
        result = *first_codepoint;
    }

    if (second_codepoint.has_value() && *second_codepoint == 0) {
        out = static_cast<uint16_t>(result);
        return ParseAcceleratorKeyStringError::Ok;
    }

    alloc_err = parser.next(parsed);
    if (alloc_err != literals::AllocatorError::Ok) {
        return ParseAcceleratorKeyStringError::OutOfMemory;
    }
    std::optional<uint32_t> third_codepoint = translator.translate(parsed);
    if (third_codepoint.has_value() && *third_codepoint != 0) {
        return ParseAcceleratorKeyStringError::AcceleratorTooLong;
    }

    if (second_codepoint.has_value()) {
        const uint32_t c = *second_codepoint;
        if (c >= 0x10000) return ParseAcceleratorKeyStringError::AcceleratorTooLong;
        result <<= 8;
        result += c;
    } else if (is_virt) {
        if (result >= 'a' && result <= 'z') result -= 0x20;
    }
    out = static_cast<uint16_t>(result);
    return ParseAcceleratorKeyStringError::Ok;
}

uint16_t ForcedOrdinal::fromBytes(literals::SourceBytes bytes) {
    size_t i = 0;
    uint32_t result = 0;
    while (std::optional<code_pages::Codepoint> codepoint =
               code_pages::codepointAt(bytes.code_page, i, bytes.slice)) {
        i += codepoint->byte_len;
        uint32_t c;
        if (codepoint->value >= 0x10000 && codepoint->value <= 0x10FFFF) {
            const uint16_t high = static_cast<uint16_t>(
                ((codepoint->value - 0x10000) >> 10) + 0xD800);
            if (result != 0) result = (result * 10) & 0x1FFFFF;
            result = (result + static_cast<uint16_t>(high - 0x30)) & 0x1FFFFF;

            const uint16_t low = static_cast<uint16_t>(
                (codepoint->value & 0x3FF) + 0xDC00);
            if (result != 0) result = (result * 10) & 0x1FFFFF;
            result = (result + static_cast<uint16_t>(low - 0x30)) & 0x1FFFFF;
            continue;
        } else if (codepoint->value == code_pages::Codepoint::invalid) {
            c = 0xFFFD;
        } else {
            c = codepoint->value;
        }
        if (result != 0) result = (result * 10) & 0x1FFFFF;
        result = (result + ((c - 0x30) & 0x1FFFFF)) & 0x1FFFFF;
    }
    return static_cast<uint16_t>(result);
}

uint16_t ForcedOrdinal::fromUtf16Le(std::u16string_view utf16) {
    uint16_t result = 0;
    for (char16_t raw_code_unit : utf16) {
        const uint16_t code_unit = static_cast<uint16_t>(raw_code_unit);
        if (result != 0) result = static_cast<uint16_t>(result * 10);
        result = static_cast<uint16_t>(result + static_cast<uint16_t>(code_unit - 0x30));
    }
    return result;
}

uint32_t FixedFileInfo::Version::mostSignificantCombinedParts() const {
    return (static_cast<uint32_t>(parts[0]) << 16) + parts[1];
}

uint32_t FixedFileInfo::Version::leastSignificantCombinedParts() const {
    return (static_cast<uint32_t>(parts[2]) << 16) + parts[3];
}

utils::Writer::Error FixedFileInfo::write(utils::Writer *writer) const {
    utils::Writer::Error err;
    err = writer->writeInt<uint32_t>(signature);
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(version);
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(file_version.mostSignificantCombinedParts());
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(file_version.leastSignificantCombinedParts());
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(product_version.mostSignificantCombinedParts());
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(product_version.leastSignificantCombinedParts());
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(file_flags_mask);
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(file_flags);
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(file_os);
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(file_type);
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(file_subtype);
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint32_t>(file_date.mostSignificantCombinedParts());
    if (err != utils::Writer::Error::Ok) return err;
    return writer->writeInt<uint32_t>(file_date.leastSignificantCombinedParts());
}

void MenuItemFlags::apply(rc::MenuItemOption option) {
    value = static_cast<uint16_t>(value | optionValue(option));
}

bool MenuItemFlags::isSet(rc::MenuItemOption option) const {
    return (value & optionValue(option)) != 0;
}

void MenuItemFlags::markLast() {
    value = static_cast<uint16_t>(value | static_cast<uint16_t>(MF::END));
}

} // namespace res
} // namespace rc
