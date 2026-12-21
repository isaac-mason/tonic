#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace rc {
namespace literals {
struct SourceBytes;
}
namespace res {
enum class RT : uint8_t;
enum class ControlClass : uint16_t;
} // namespace res

namespace rc {

enum class ResourceType {
    accelerators,
    bitmap,
    cursor,
    dialog,
    dialogex,
    dlginclude,
    dlginit,
    font,
    html,
    icon,
    menu,
    menuex,
    messagetable,
    plugplay,
    rcdata,
    stringtable,
    toolbar,
    user_defined,
    versioninfo,
    vxd,
    cursor_num,
    icon_num,
    string_num,
    anicursor_num,
    aniicon_num,
    fontdir_num,
    manifest_num,
};

template <typename T>
struct StaticStringMapEntry {
    std::string_view key;
    T value;
};

inline constexpr std::array<StaticStringMapEntry<ResourceType>, 19> ResourceType_map = {{
    {"ACCELERATORS", ResourceType::accelerators},
    {"BITMAP", ResourceType::bitmap},
    {"CURSOR", ResourceType::cursor},
    {"DIALOG", ResourceType::dialog},
    {"DIALOGEX", ResourceType::dialogex},
    {"DLGINCLUDE", ResourceType::dlginclude},
    {"DLGINIT", ResourceType::dlginit},
    {"FONT", ResourceType::font},
    {"HTML", ResourceType::html},
    {"ICON", ResourceType::icon},
    {"MENU", ResourceType::menu},
    {"MENUEX", ResourceType::menuex},
    {"MESSAGETABLE", ResourceType::messagetable},
    {"PLUGPLAY", ResourceType::plugplay},
    {"RCDATA", ResourceType::rcdata},
    {"STRINGTABLE", ResourceType::stringtable},
    {"TOOLBAR", ResourceType::toolbar},
    {"VERSIONINFO", ResourceType::versioninfo},
    {"VXD", ResourceType::vxd},
}};

ResourceType fromString(literals::SourceBytes bytes);
ResourceType fromRT(res::RT rt);
bool canUseRawData(ResourceType resource);
const char *nameForErrorDisplay(ResourceType resource);

enum class OptionalStatements {
    characteristics,
    language,
    version,
    caption,
    class_,
    exstyle,
    font,
    menu,
    style,
};

inline constexpr std::array<StaticStringMapEntry<OptionalStatements>, 3> OptionalStatements_map = {{
    {"CHARACTERISTICS", OptionalStatements::characteristics},
    {"LANGUAGE", OptionalStatements::language},
    {"VERSION", OptionalStatements::version},
}};

inline constexpr std::array<StaticStringMapEntry<OptionalStatements>, 6> OptionalStatements_dialog_map = {{
    {"CAPTION", OptionalStatements::caption},
    {"CLASS", OptionalStatements::class_},
    {"EXSTYLE", OptionalStatements::exstyle},
    {"FONT", OptionalStatements::font},
    {"MENU", OptionalStatements::menu},
    {"STYLE", OptionalStatements::style},
}};

enum class Control {
    auto3state,
    autocheckbox,
    autoradiobutton,
    checkbox,
    combobox,
    control,
    ctext,
    defpushbutton,
    edittext,
    hedit,
    iedit,
    groupbox,
    icon,
    listbox,
    ltext,
    pushbox,
    pushbutton,
    radiobutton,
    rtext,
    scrollbar,
    state3,
    userbutton,
};

inline constexpr std::array<StaticStringMapEntry<Control>, 22> Control_map = {{
    {"AUTO3STATE", Control::auto3state},
    {"AUTOCHECKBOX", Control::autocheckbox},
    {"AUTORADIOBUTTON", Control::autoradiobutton},
    {"CHECKBOX", Control::checkbox},
    {"COMBOBOX", Control::combobox},
    {"CONTROL", Control::control},
    {"CTEXT", Control::ctext},
    {"DEFPUSHBUTTON", Control::defpushbutton},
    {"EDITTEXT", Control::edittext},
    {"HEDIT", Control::hedit},
    {"IEDIT", Control::iedit},
    {"GROUPBOX", Control::groupbox},
    {"ICON", Control::icon},
    {"LISTBOX", Control::listbox},
    {"LTEXT", Control::ltext},
    {"PUSHBOX", Control::pushbox},
    {"PUSHBUTTON", Control::pushbutton},
    {"RADIOBUTTON", Control::radiobutton},
    {"RTEXT", Control::rtext},
    {"SCROLLBAR", Control::scrollbar},
    {"STATE3", Control::state3},
    {"USERBUTTON", Control::userbutton},
}};

bool hasTextParam(Control control);

struct ControlClass {
    inline static constexpr std::array<std::pair<std::string_view, res::ControlClass>, 6> map = {{
        {"BUTTON", static_cast<res::ControlClass>(0x80)},
        {"EDIT", static_cast<res::ControlClass>(0x81)},
        {"STATIC", static_cast<res::ControlClass>(0x82)},
        {"LISTBOX", static_cast<res::ControlClass>(0x83)},
        {"SCROLLBAR", static_cast<res::ControlClass>(0x84)},
        {"COMBOBOX", static_cast<res::ControlClass>(0x85)},
    }};

    static std::optional<res::ControlClass> fromWideString(std::u16string_view str);
};

enum class MenuItem {
    menuitem,
    popup,
};

inline constexpr std::array<StaticStringMapEntry<MenuItem>, 2> MenuItem_map = {{
    {"MENUITEM", MenuItem::menuitem},
    {"POPUP", MenuItem::popup},
}};

bool isSeparator(std::string_view bytes);

enum class MenuItemOption {
    checked,
    grayed,
    help,
    inactive,
    menubarbreak,
    menubreak,
};

inline constexpr std::array<StaticStringMapEntry<MenuItemOption>, 6> MenuItemOption_map = {{
    {"CHECKED", MenuItemOption::checked},
    {"GRAYED", MenuItemOption::grayed},
    {"HELP", MenuItemOption::help},
    {"INACTIVE", MenuItemOption::inactive},
    {"MENUBARBREAK", MenuItemOption::menubarbreak},
    {"MENUBREAK", MenuItemOption::menubreak},
}};

enum class ToolbarButton {
    button,
    separator,
};

inline constexpr std::array<StaticStringMapEntry<ToolbarButton>, 2> ToolbarButton_map = {{
    {"BUTTON", ToolbarButton::button},
    {"SEPARATOR", ToolbarButton::separator},
}};

enum class VersionInfo {
    file_version,
    product_version,
    file_flags_mask,
    file_flags,
    file_os,
    file_type,
    file_subtype,
};

inline constexpr std::array<StaticStringMapEntry<VersionInfo>, 7> VersionInfo_map = {{
    {"FILEVERSION", VersionInfo::file_version},
    {"PRODUCTVERSION", VersionInfo::product_version},
    {"FILEFLAGSMASK", VersionInfo::file_flags_mask},
    {"FILEFLAGS", VersionInfo::file_flags},
    {"FILEOS", VersionInfo::file_os},
    {"FILETYPE", VersionInfo::file_type},
    {"FILESUBTYPE", VersionInfo::file_subtype},
}};

enum class VersionBlock {
    block,
    value,
};

inline constexpr std::array<StaticStringMapEntry<VersionBlock>, 2> VersionBlock_map = {{
    {"BLOCK", VersionBlock::block},
    {"VALUE", VersionBlock::value},
}};

enum class TopLevelKeywords {
    language,
    version,
    characteristics,
    stringtable,
};

inline constexpr std::array<StaticStringMapEntry<TopLevelKeywords>, 4> TopLevelKeywords_map = {{
    {"LANGUAGE", TopLevelKeywords::language},
    {"VERSION", TopLevelKeywords::version},
    {"CHARACTERISTICS", TopLevelKeywords::characteristics},
    {"STRINGTABLE", TopLevelKeywords::stringtable},
}};

enum class CommonResourceAttributes {
    preload,
    loadoncall,
    fixed,
    moveable,
    discardable,
    pure,
    impure,
    shared,
    nonshared,
};

inline constexpr std::array<StaticStringMapEntry<CommonResourceAttributes>, 9> CommonResourceAttributes_map = {{
    {"PRELOAD", CommonResourceAttributes::preload},
    {"LOADONCALL", CommonResourceAttributes::loadoncall},
    {"FIXED", CommonResourceAttributes::fixed},
    {"MOVEABLE", CommonResourceAttributes::moveable},
    {"DISCARDABLE", CommonResourceAttributes::discardable},
    {"PURE", CommonResourceAttributes::pure},
    {"IMPURE", CommonResourceAttributes::impure},
    {"SHARED", CommonResourceAttributes::shared},
    {"NONSHARED", CommonResourceAttributes::nonshared},
}};

enum class AcceleratorTypeAndOptions {
    virtkey,
    ascii,
    noinvert,
    alt,
    shift,
    control,
};

inline constexpr std::array<StaticStringMapEntry<AcceleratorTypeAndOptions>, 6> AcceleratorTypeAndOptions_map = {{
    {"VIRTKEY", AcceleratorTypeAndOptions::virtkey},
    {"ASCII", AcceleratorTypeAndOptions::ascii},
    {"NOINVERT", AcceleratorTypeAndOptions::noinvert},
    {"ALT", AcceleratorTypeAndOptions::alt},
    {"SHIFT", AcceleratorTypeAndOptions::shift},
    {"CONTROL", AcceleratorTypeAndOptions::control},
}};

} // namespace rc
} // namespace rc
