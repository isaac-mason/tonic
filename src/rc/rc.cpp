#include "rc/rc.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "rc/literals.h"
#include "rc/res.h"
#include "rc/utils.h"

namespace rc {
namespace rc {

namespace {

/// Reproduces rc.ascii.eqlIgnoreCaseW.
bool eqlIgnoreCaseW(std::u16string_view a, std::u16string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
        uint16_t a_c = a[i];
        uint16_t b_c = b[i];
        if (a_c < 128) {
            if (utils::asciiToLower(static_cast<char>(a_c)) != utils::asciiToLower(static_cast<char>(b_c))) return false;
        } else {
            if (a_c != b_c) return false;
        }
    }
    return true;
}

} // namespace

ResourceType fromString(literals::SourceBytes bytes) {
    alignas(res::NameOrOrdinal) unsigned char storage[sizeof(res::NameOrOrdinal)];
    res::NameOrOrdinal *maybe_ordinal = reinterpret_cast<res::NameOrOrdinal *>(storage);
    if (res::NameOrOrdinal::maybeOrdinalFromString(bytes, *maybe_ordinal)) {
        uint16_t ordinal = maybe_ordinal->ordinal;
        if (ordinal >= 256) return ResourceType::user_defined;
        return fromRT(static_cast<res::RT>(ordinal));
    }
    for (const StaticStringMapEntry<ResourceType> &entry : ResourceType_map) {
        if (utils::asciiEqlIgnoreCase(bytes.slice, entry.key)) return entry.value;
    }
    return ResourceType::user_defined;
}

ResourceType fromRT(res::RT rt) {
    switch (rt) {
    case res::RT::ACCELERATOR: return ResourceType::accelerators;
    case res::RT::ANICURSOR: return ResourceType::anicursor_num;
    case res::RT::ANIICON: return ResourceType::aniicon_num;
    case res::RT::BITMAP: return ResourceType::bitmap;
    case res::RT::CURSOR: return ResourceType::cursor_num;
    case res::RT::DIALOG: return ResourceType::dialog;
    case res::RT::DLGINCLUDE: return ResourceType::dlginclude;
    case res::RT::DLGINIT: return ResourceType::dlginit;
    case res::RT::FONT: return ResourceType::font;
    case res::RT::FONTDIR: return ResourceType::fontdir_num;
    case res::RT::GROUP_CURSOR: return ResourceType::cursor;
    case res::RT::GROUP_ICON: return ResourceType::icon;
    case res::RT::HTML: return ResourceType::html;
    case res::RT::ICON: return ResourceType::icon_num;
    case res::RT::MANIFEST: return ResourceType::manifest_num;
    case res::RT::MENU: return ResourceType::menu;
    case res::RT::MESSAGETABLE: return ResourceType::messagetable;
    case res::RT::PLUGPLAY: return ResourceType::plugplay;
    case res::RT::RCDATA: return ResourceType::rcdata;
    case res::RT::STRING: return ResourceType::string_num;
    case res::RT::TOOLBAR: return ResourceType::toolbar;
    case res::RT::VERSION: return ResourceType::versioninfo;
    case res::RT::VXD: return ResourceType::vxd;
    }
    return ResourceType::user_defined;
}

bool canUseRawData(ResourceType resource) {
    switch (resource) {
    case ResourceType::user_defined:
    case ResourceType::html:
    case ResourceType::plugplay:
    case ResourceType::rcdata:
    case ResourceType::vxd:
    case ResourceType::manifest_num:
    case ResourceType::dlginit:
        return true;
    default:
        return false;
    }
}

const char *nameForErrorDisplay(ResourceType resource) {
    switch (resource) {
    case ResourceType::accelerators: return "accelerators";
    case ResourceType::bitmap: return "bitmap";
    case ResourceType::cursor: return "cursor";
    case ResourceType::dialog: return "dialog";
    case ResourceType::dialogex: return "dialogex";
    case ResourceType::dlginclude: return "dlginclude";
    case ResourceType::dlginit: return "dlginit";
    case ResourceType::font: return "font";
    case ResourceType::html: return "html";
    case ResourceType::icon: return "icon";
    case ResourceType::menu: return "menu";
    case ResourceType::menuex: return "menuex";
    case ResourceType::messagetable: return "messagetable";
    case ResourceType::plugplay: return "plugplay";
    case ResourceType::rcdata: return "rcdata";
    case ResourceType::stringtable: return "stringtable";
    case ResourceType::toolbar: return "toolbar";
    case ResourceType::versioninfo: return "versioninfo";
    case ResourceType::vxd: return "vxd";
    case ResourceType::user_defined: return "user-defined";
    case ResourceType::cursor_num: return "1 (cursor)";
    case ResourceType::icon_num: return "3 (icon)";
    case ResourceType::string_num: return "6 (string)";
    case ResourceType::anicursor_num: return "21 (anicursor)";
    case ResourceType::aniicon_num: return "22 (aniicon)";
    case ResourceType::fontdir_num: return "7 (fontdir)";
    case ResourceType::manifest_num: return "24 (manifest)";
    }
    return "user-defined";
}

bool hasTextParam(Control control) {
    switch (control) {
    case Control::scrollbar:
    case Control::listbox:
    case Control::iedit:
    case Control::hedit:
    case Control::edittext:
    case Control::combobox:
        return false;
    default:
        return true;
    }
}

std::optional<res::ControlClass> ControlClass::fromWideString(std::u16string_view str) {
    if (eqlIgnoreCaseW(str, u"BUTTON")) return res::ControlClass::button;
    if (eqlIgnoreCaseW(str, u"EDIT")) return res::ControlClass::edit;
    if (eqlIgnoreCaseW(str, u"STATIC")) return res::ControlClass::static_;
    if (eqlIgnoreCaseW(str, u"LISTBOX")) return res::ControlClass::listbox;
    if (eqlIgnoreCaseW(str, u"SCROLLBAR")) return res::ControlClass::scrollbar;
    if (eqlIgnoreCaseW(str, u"COMBOBOX")) return res::ControlClass::combobox;
    return std::nullopt;
}

bool isSeparator(std::string_view bytes) {
    return utils::asciiEqlIgnoreCase(bytes, "SEPARATOR");
}

} // namespace rc
} // namespace rc
