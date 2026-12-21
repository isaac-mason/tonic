#include "rc/lang.h"

#include <vector>

#include "rc/utils.h"

namespace rc {
namespace lang {

namespace {

/// This function is specific to how the Win32 RC command line interprets
/// language IDs specified as integers.
/// - Always interpreted as hexadecimal, but explicit 0x prefix is also allowed
/// - Wraps on overflow of u16
/// - Stops parsing on any invalid hexadecimal digits
/// - Errors if a digit is not the first char
/// - `-` (negative) prefix is allowed
bool isAllAlphabetic(std::string_view str) {
    for (char c : str) {
        if (!utils::asciiIsAlphabetic(c)) return false;
    }
    return true;
}

bool isAllAlphanumeric(std::string_view str) {
    for (char c : str) {
        if (!utils::asciiIsAlphanumeric(c)) return false;
    }
    return true;
}

bool isAllNumeric(std::string_view str) {
    for (char c : str) {
        if (!utils::asciiIsDigit(c)) return false;
    }
    return true;
}

std::string_view normalizeTag(std::string_view tag, char *buf) {
    for (size_t i = 0; i < tag.size(); i++) {
        char c = tag[i];
        if (c == '-')
            buf[i] = '_';
        else
            buf[i] = utils::asciiToLower(c);
    }
    return std::string_view(buf, tag.size());
}

} // namespace

struct LanguageIdFieldName {
    std::string_view name;
    LanguageId id;
};
extern const LanguageIdFieldName language_id_field_names[];
extern const size_t language_id_field_name_count;

ParseIntError parseInt(std::string_view str, uint16_t &result_out) {
    uint16_t result = 0;
    const uint8_t radix = 16;
    std::string_view buf = str;

    enum class Prefix { none, minus };
    Prefix prefix = Prefix::none;
    switch (buf[0]) {
    case '-':
        prefix = Prefix::minus;
        buf = buf.substr(1);
        break;
    default:
        break;
    }

    if (buf.size() > 2 && buf[0] == '0' && buf[1] == 'x') {
        buf = buf.substr(2);
    }

    for (size_t i = 0; i < buf.size(); i++) {
        char c = buf[i];
        uint8_t digit;
        if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || (c >= '0' && c <= '9')) {
            // On invalid digit for the radix, just stop parsing but don't fail
            std::optional<uint8_t> digit_opt = utils::charToDigit(c, radix);
            if (!digit_opt.has_value()) break;
            digit = *digit_opt;
        } else {
            // First digit must be valid
            if (i == 0) {
                return ParseIntError::InvalidLanguageId;
            }
            break;
        }

        if (result != 0) {
            result = static_cast<uint16_t>(result * radix);
        }
        result = static_cast<uint16_t>(result + digit);
    }

    switch (prefix) {
    case Prefix::none:
        break;
    case Prefix::minus:
        result = static_cast<uint16_t>(0 - result);
        break;
    }

    result_out = result;
    return ParseIntError::Ok;
}

TagToIntError tagToInt(std::string_view tag, uint16_t &result) {
    std::optional<LanguageId> maybe_id;
    TagToIdError err = tagToId(tag, maybe_id);
    if (err != TagToIdError::Ok) return TagToIntError::InvalidLanguageTag;
    if (maybe_id.has_value()) {
        result = static_cast<uint16_t>(*maybe_id);
    } else {
        result = LOCALE_CUSTOM_UNSPECIFIED;
    }
    return TagToIntError::Ok;
}

TagToIdError tagToId(std::string_view tag, std::optional<LanguageId> &out) {
    Parsed parsed;
    ParseError err = parse(tag, parsed);
    if (err != ParseError::Ok) return TagToIdError::InvalidLanguageTag;
    // There are currently no language tags with assigned IDs that have
    // multiple suffixes, so we can skip the lookup.
    if (parsed.multiple_suffixes) {
        out = std::nullopt;
        return TagToIdError::Ok;
    }
    size_t longest_known_tag = 0;
    for (size_t i = 0; i < language_id_field_name_count; i++) {
        if (language_id_field_names[i].name.size() > longest_known_tag) {
            longest_known_tag = language_id_field_names[i].name.size();
        }
    }
    // If the tag is longer than the longest tag that has an assigned ID,
    // then we can skip the lookup.
    if (tag.size() > longest_known_tag) {
        out = std::nullopt;
        return TagToIdError::Ok;
    }
    // To allow e.g. `de-de_phoneb` to get looked up as `de-de`, we need to
    // omit the suffix, but only if the tag contains a valid alternate sort order.
    std::string_view tag_to_normalize = parsed.isSuffixValidSortOrder()
        ? tag.substr(0, tag.size() - (parsed.suffix->size() + 1))
        : tag;
    std::vector<char> normalized_buf(longest_known_tag);
    std::string_view normalized_tag = normalizeTag(tag_to_normalize, normalized_buf.data());
    for (size_t i = 0; i < language_id_field_name_count; i++) {
        if (language_id_field_names[i].name == normalized_tag) {
            out = language_id_field_names[i].id;
            return TagToIdError::Ok;
        }
    }
    // special case for a tag that has been mapped to the same ID
    // twice.
    if (normalized_tag == "ff_latn_ng") {
        out = LanguageId::ff_ng;
        return TagToIdError::Ok;
    }
    out = std::nullopt;
    return TagToIdError::Ok;
}

uint16_t MAKELANGID(uint16_t primary, uint8_t sublang) {
    return static_cast<uint16_t>((static_cast<uint16_t>(primary) << 10) | sublang);
}

ParseError parse(std::string_view lang_tag, Parsed &out) {
    utils::SplitAny it = utils::splitAny(lang_tag, "-_");
    std::string_view lang_code = it.first();
    bool is_valid_lang_code = lang_code.size() >= 1 && lang_code.size() <= 3 && isAllAlphabetic(lang_code);
    if (!is_valid_lang_code) return ParseError::InvalidLanguageTag;
    Parsed parsed;
    parsed.language_code = lang_code;
    // The second part could be a script tag, a country code, or a suffix
    std::optional<std::string_view> part_opt = it.next();
    if (part_opt.has_value()) {
        std::string_view part_str = *part_opt;
        // The lang code being length 1 behaves strangely, so fully special case it.
        if (lang_code.size() == 1) {
            // This is almost certainly not the 'right' way to do this, but I don't have a method
            // to determine how exactly these language tags are parsed, and it seems like
            // suffix parsing rules apply generally (digits allowed, length of 1 to 8).
            //
            // However, because we want to be able to lookup `x-iv-mathan` normally without
            // `multiple_suffixes` being set to true, we need to make sure to treat two-length
            // alphabetic parts as a country code.
            if (part_str.size() == 2 && isAllAlphabetic(part_str)) {
                parsed.country_code = part_str;
            }
            // Everything else, though, we can just throw into the suffix as long as the normal
            // rules apply.
            else if (part_str.size() > 0 && part_str.size() <= 8 && isAllAlphanumeric(part_str)) {
                parsed.suffix = part_str;
            } else {
                return ParseError::InvalidLanguageTag;
            }
        } else if (part_str.size() == 4 && isAllAlphabetic(part_str)) {
            parsed.script_tag = part_str;
        } else if (part_str.size() == 2 && isAllAlphabetic(part_str)) {
            parsed.country_code = part_str;
        }
        // Only a 3-len numeric suffix is allowed as the second part of a tag
        else if (part_str.size() == 3 && isAllNumeric(part_str)) {
            parsed.suffix = part_str;
        }
        // Special case for qps-ploca and qps-plocm
        else if (utils::asciiEqlIgnoreCase(lang_code, "qps") &&
            (utils::asciiEqlIgnoreCase(part_str, "ploca") ||
                utils::asciiEqlIgnoreCase(part_str, "plocm")))
        {
            parsed.suffix = part_str;
        } else {
            return ParseError::InvalidLanguageTag;
        }
    } else {
        // If there's no part besides a 1-len lang code, then it is malformed
        if (lang_code.size() == 1) return ParseError::InvalidLanguageTag;
        out = parsed;
        return ParseError::Ok;
    }
    if (parsed.script_tag.has_value()) {
        std::optional<std::string_view> script_part = it.next();
        if (script_part.has_value()) {
            if (script_part->size() == 2 && isAllAlphabetic(*script_part)) {
                parsed.country_code = *script_part;
            } else {
                // Suffix is not allowed when a country code is not present.
                return ParseError::InvalidLanguageTag;
            }
        } else {
            out = parsed;
            return ParseError::Ok;
        }
    }
    // We've now parsed any potential script tag/country codes, so anything remaining
    // is a suffix
    for (std::optional<std::string_view> suffix_part = it.next(); suffix_part.has_value(); suffix_part = it.next()) {
        std::string_view part_str = *suffix_part;
        if (part_str.size() == 0 || part_str.size() > 8 || !isAllAlphanumeric(part_str)) {
            return ParseError::InvalidLanguageTag;
        }
        if (!parsed.suffix.has_value()) {
            parsed.suffix = part_str;
        } else {
            // In theory we could return early here but we still want to validate
            // that each part is a valid suffix all the way to the end, e.g.
            // we should reject `en-us-suffix-a-b-c-!!!` because of the invalid `!!!`
            // suffix part.
            parsed.multiple_suffixes = true;
        }
    }
    out = parsed;
    return ParseError::Ok;
}

/// https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-lcid/70feba9f-294e-491e-b6eb-56532684c37f
/// See the table following this text: "Alternate sorts can be selected by using one of the identifiers from the following table."
const Parsed valid_alternate_sorts[] = {
    // Note: x-IV-mathan is omitted due to how lookups are implemented.
    //       This table is used to make e.g. `de-de_phoneb` get looked up
    //       as `de-de` (the suffix is omitted for the lookup), but x-iv-mathan
    //       instead needs to be looked up with the suffix included because
    //       `x-iv` is not a tag with an assigned ID.
    {"de", std::nullopt, std::optional<std::string_view>("de"), std::optional<std::string_view>("phoneb"), false},
    {"hu", std::nullopt, std::optional<std::string_view>("hu"), std::optional<std::string_view>("tchncl"), false},
    {"ka", std::nullopt, std::optional<std::string_view>("ge"), std::optional<std::string_view>("modern"), false},
    {"zh", std::nullopt, std::optional<std::string_view>("cn"), std::optional<std::string_view>("stroke"), false},
    {"zh", std::nullopt, std::optional<std::string_view>("sg"), std::optional<std::string_view>("stroke"), false},
    {"zh", std::nullopt, std::optional<std::string_view>("mo"), std::optional<std::string_view>("stroke"), false},
    {"zh", std::nullopt, std::optional<std::string_view>("tw"), std::optional<std::string_view>("pronun"), false},
    {"zh", std::nullopt, std::optional<std::string_view>("tw"), std::optional<std::string_view>("radstr"), false},
    {"ja", std::nullopt, std::optional<std::string_view>("jp"), std::optional<std::string_view>("radstr"), false},
    {"zh", std::nullopt, std::optional<std::string_view>("hk"), std::optional<std::string_view>("radstr"), false},
    {"zh", std::nullopt, std::optional<std::string_view>("mo"), std::optional<std::string_view>("radstr"), false},
    {"zh", std::nullopt, std::optional<std::string_view>("cn"), std::optional<std::string_view>("phoneb"), false},
    {"zh", std::nullopt, std::optional<std::string_view>("sg"), std::optional<std::string_view>("phoneb"), false},
};
bool Parsed::isSuffixValidSortOrder() const {
    if (!country_code.has_value()) return false;
    if (!suffix.has_value()) return false;
    if (script_tag.has_value()) return false;
    if (multiple_suffixes) return false;
    for (const Parsed &valid_sort : valid_alternate_sorts) {
        if (utils::asciiEqlIgnoreCase(valid_sort.language_code, language_code) &&
            utils::asciiEqlIgnoreCase(valid_sort.country_code.value(), country_code.value()) &&
            utils::asciiEqlIgnoreCase(valid_sort.suffix.value(), suffix.value()))
        {
            return true;
        }
    }
    return false;
}

const LanguageIdFieldName language_id_field_names[] = {
    { "af", LanguageId::af },
    { "af_za", LanguageId::af_za },
    { "sq", LanguageId::sq },
    { "sq_al", LanguageId::sq_al },
    { "gsw", LanguageId::gsw },
    { "gsw_fr", LanguageId::gsw_fr },
    { "am", LanguageId::am },
    { "am_et", LanguageId::am_et },
    { "ar", LanguageId::ar },
    { "ar_dz", LanguageId::ar_dz },
    { "ar_bh", LanguageId::ar_bh },
    { "ar_eg", LanguageId::ar_eg },
    { "ar_iq", LanguageId::ar_iq },
    { "ar_jo", LanguageId::ar_jo },
    { "ar_kw", LanguageId::ar_kw },
    { "ar_lb", LanguageId::ar_lb },
    { "ar_ly", LanguageId::ar_ly },
    { "ar_ma", LanguageId::ar_ma },
    { "ar_om", LanguageId::ar_om },
    { "ar_qa", LanguageId::ar_qa },
    { "ar_sa", LanguageId::ar_sa },
    { "ar_sy", LanguageId::ar_sy },
    { "ar_tn", LanguageId::ar_tn },
    { "ar_ae", LanguageId::ar_ae },
    { "ar_ye", LanguageId::ar_ye },
    { "hy", LanguageId::hy },
    { "hy_am", LanguageId::hy_am },
    { "as", LanguageId::as },
    { "as_in", LanguageId::as_in },
    { "az_cyrl", LanguageId::az_cyrl },
    { "az_cyrl_az", LanguageId::az_cyrl_az },
    { "az", LanguageId::az },
    { "az_latn", LanguageId::az_latn },
    { "az_latn_az", LanguageId::az_latn_az },
    { "bn", LanguageId::bn },
    { "bn_bd", LanguageId::bn_bd },
    { "bn_in", LanguageId::bn_in },
    { "ba", LanguageId::ba },
    { "ba_ru", LanguageId::ba_ru },
    { "eu", LanguageId::eu },
    { "eu_es", LanguageId::eu_es },
    { "be", LanguageId::be },
    { "be_by", LanguageId::be_by },
    { "bs_cyrl", LanguageId::bs_cyrl },
    { "bs_cyrl_ba", LanguageId::bs_cyrl_ba },
    { "bs_latn", LanguageId::bs_latn },
    { "bs", LanguageId::bs },
    { "bs_latn_ba", LanguageId::bs_latn_ba },
    { "br", LanguageId::br },
    { "br_fr", LanguageId::br_fr },
    { "bg", LanguageId::bg },
    { "bg_bg", LanguageId::bg_bg },
    { "my", LanguageId::my },
    { "my_mm", LanguageId::my_mm },
    { "ca", LanguageId::ca },
    { "ca_es", LanguageId::ca_es },
    { "tzm_arab_ma", LanguageId::tzm_arab_ma },
    { "ku", LanguageId::ku },
    { "ku_arab", LanguageId::ku_arab },
    { "ku_arab_iq", LanguageId::ku_arab_iq },
    { "chr", LanguageId::chr },
    { "chr_cher", LanguageId::chr_cher },
    { "chr_cher_us", LanguageId::chr_cher_us },
    { "zh_hans", LanguageId::zh_hans },
    { "zh", LanguageId::zh },
    { "zh_cn", LanguageId::zh_cn },
    { "zh_sg", LanguageId::zh_sg },
    { "zh_hant", LanguageId::zh_hant },
    { "zh_hk", LanguageId::zh_hk },
    { "zh_mo", LanguageId::zh_mo },
    { "zh_tw", LanguageId::zh_tw },
    { "co", LanguageId::co },
    { "co_fr", LanguageId::co_fr },
    { "hr", LanguageId::hr },
    { "hr_hr", LanguageId::hr_hr },
    { "hr_ba", LanguageId::hr_ba },
    { "cs", LanguageId::cs },
    { "cs_cz", LanguageId::cs_cz },
    { "da", LanguageId::da },
    { "da_dk", LanguageId::da_dk },
    { "prs", LanguageId::prs },
    { "prs_af", LanguageId::prs_af },
    { "dv", LanguageId::dv },
    { "dv_mv", LanguageId::dv_mv },
    { "nl", LanguageId::nl },
    { "nl_be", LanguageId::nl_be },
    { "nl_nl", LanguageId::nl_nl },
    { "dz_bt", LanguageId::dz_bt },
    { "en", LanguageId::en },
    { "en_au", LanguageId::en_au },
    { "en_bz", LanguageId::en_bz },
    { "en_ca", LanguageId::en_ca },
    { "en_029", LanguageId::en_029 },
    { "en_hk", LanguageId::en_hk },
    { "en_in", LanguageId::en_in },
    { "en_ie", LanguageId::en_ie },
    { "en_jm", LanguageId::en_jm },
    { "en_my", LanguageId::en_my },
    { "en_nz", LanguageId::en_nz },
    { "en_ph", LanguageId::en_ph },
    { "en_sg", LanguageId::en_sg },
    { "en_za", LanguageId::en_za },
    { "en_tt", LanguageId::en_tt },
    { "en_ae", LanguageId::en_ae },
    { "en_gb", LanguageId::en_gb },
    { "en_us", LanguageId::en_us },
    { "en_zw", LanguageId::en_zw },
    { "et", LanguageId::et },
    { "et_ee", LanguageId::et_ee },
    { "fo", LanguageId::fo },
    { "fo_fo", LanguageId::fo_fo },
    { "fil", LanguageId::fil },
    { "fil_ph", LanguageId::fil_ph },
    { "fi", LanguageId::fi },
    { "fi_fi", LanguageId::fi_fi },
    { "fr", LanguageId::fr },
    { "fr_be", LanguageId::fr_be },
    { "fr_cm", LanguageId::fr_cm },
    { "fr_ca", LanguageId::fr_ca },
    { "fr_029", LanguageId::fr_029 },
    { "fr_cd", LanguageId::fr_cd },
    { "fr_ci", LanguageId::fr_ci },
    { "fr_fr", LanguageId::fr_fr },
    { "fr_ht", LanguageId::fr_ht },
    { "fr_lu", LanguageId::fr_lu },
    { "fr_ml", LanguageId::fr_ml },
    { "fr_ma", LanguageId::fr_ma },
    { "fr_mc", LanguageId::fr_mc },
    { "fr_re", LanguageId::fr_re },
    { "fr_sn", LanguageId::fr_sn },
    { "fr_ch", LanguageId::fr_ch },
    { "fy", LanguageId::fy },
    { "fy_nl", LanguageId::fy_nl },
    { "ff", LanguageId::ff },
    { "ff_latn", LanguageId::ff_latn },
    { "ff_ng", LanguageId::ff_ng },
    { "ff_latn_sn", LanguageId::ff_latn_sn },
    { "gl", LanguageId::gl },
    { "gl_es", LanguageId::gl_es },
    { "ka", LanguageId::ka },
    { "ka_ge", LanguageId::ka_ge },
    { "de", LanguageId::de },
    { "de_at", LanguageId::de_at },
    { "de_de", LanguageId::de_de },
    { "de_li", LanguageId::de_li },
    { "de_lu", LanguageId::de_lu },
    { "de_ch", LanguageId::de_ch },
    { "el", LanguageId::el },
    { "el_gr", LanguageId::el_gr },
    { "kl", LanguageId::kl },
    { "kl_gl", LanguageId::kl_gl },
    { "gn", LanguageId::gn },
    { "gn_py", LanguageId::gn_py },
    { "gu", LanguageId::gu },
    { "gu_in", LanguageId::gu_in },
    { "ha", LanguageId::ha },
    { "ha_latn", LanguageId::ha_latn },
    { "ha_latn_ng", LanguageId::ha_latn_ng },
    { "haw", LanguageId::haw },
    { "haw_us", LanguageId::haw_us },
    { "he", LanguageId::he },
    { "he_il", LanguageId::he_il },
    { "hi", LanguageId::hi },
    { "hi_in", LanguageId::hi_in },
    { "hu", LanguageId::hu },
    { "hu_hu", LanguageId::hu_hu },
    { "is", LanguageId::is },
    { "is_is", LanguageId::is_is },
    { "ig", LanguageId::ig },
    { "ig_ng", LanguageId::ig_ng },
    { "id", LanguageId::id },
    { "id_id", LanguageId::id_id },
    { "iu", LanguageId::iu },
    { "iu_latn", LanguageId::iu_latn },
    { "iu_latn_ca", LanguageId::iu_latn_ca },
    { "iu_cans", LanguageId::iu_cans },
    { "iu_cans_ca", LanguageId::iu_cans_ca },
    { "ga", LanguageId::ga },
    { "ga_ie", LanguageId::ga_ie },
    { "it", LanguageId::it },
    { "it_it", LanguageId::it_it },
    { "it_ch", LanguageId::it_ch },
    { "ja", LanguageId::ja },
    { "ja_jp", LanguageId::ja_jp },
    { "kn", LanguageId::kn },
    { "kn_in", LanguageId::kn_in },
    { "kr_latn_ng", LanguageId::kr_latn_ng },
    { "ks", LanguageId::ks },
    { "ks_arab", LanguageId::ks_arab },
    { "ks_deva_in", LanguageId::ks_deva_in },
    { "kk", LanguageId::kk },
    { "kk_kz", LanguageId::kk_kz },
    { "km", LanguageId::km },
    { "km_kh", LanguageId::km_kh },
    { "quc", LanguageId::quc },
    { "quc_latn_gt", LanguageId::quc_latn_gt },
    { "rw", LanguageId::rw },
    { "rw_rw", LanguageId::rw_rw },
    { "sw", LanguageId::sw },
    { "sw_ke", LanguageId::sw_ke },
    { "kok", LanguageId::kok },
    { "kok_in", LanguageId::kok_in },
    { "ko", LanguageId::ko },
    { "ko_kr", LanguageId::ko_kr },
    { "ky", LanguageId::ky },
    { "ky_kg", LanguageId::ky_kg },
    { "lo", LanguageId::lo },
    { "lo_la", LanguageId::lo_la },
    { "la_va", LanguageId::la_va },
    { "lv", LanguageId::lv },
    { "lv_lv", LanguageId::lv_lv },
    { "lt", LanguageId::lt },
    { "lt_lt", LanguageId::lt_lt },
    { "dsb", LanguageId::dsb },
    { "dsb_de", LanguageId::dsb_de },
    { "lb", LanguageId::lb },
    { "lb_lu", LanguageId::lb_lu },
    { "mk", LanguageId::mk },
    { "mk_mk", LanguageId::mk_mk },
    { "ms", LanguageId::ms },
    { "ms_bn", LanguageId::ms_bn },
    { "ms_my", LanguageId::ms_my },
    { "ml", LanguageId::ml },
    { "ml_in", LanguageId::ml_in },
    { "mt", LanguageId::mt },
    { "mt_mt", LanguageId::mt_mt },
    { "mi", LanguageId::mi },
    { "mi_nz", LanguageId::mi_nz },
    { "arn", LanguageId::arn },
    { "arn_cl", LanguageId::arn_cl },
    { "mr", LanguageId::mr },
    { "mr_in", LanguageId::mr_in },
    { "moh", LanguageId::moh },
    { "moh_ca", LanguageId::moh_ca },
    { "mn", LanguageId::mn },
    { "mn_cyrl", LanguageId::mn_cyrl },
    { "mn_mn", LanguageId::mn_mn },
    { "mn_mong", LanguageId::mn_mong },
    { "mn_mong_cn", LanguageId::mn_mong_cn },
    { "mn_mong_mn", LanguageId::mn_mong_mn },
    { "ne", LanguageId::ne },
    { "ne_in", LanguageId::ne_in },
    { "ne_np", LanguageId::ne_np },
    { "no", LanguageId::no },
    { "nb", LanguageId::nb },
    { "nb_no", LanguageId::nb_no },
    { "nn", LanguageId::nn },
    { "nn_no", LanguageId::nn_no },
    { "oc", LanguageId::oc },
    { "oc_fr", LanguageId::oc_fr },
    { "or", LanguageId::or_ },
    { "or_in", LanguageId::or_in },
    { "om", LanguageId::om },
    { "om_et", LanguageId::om_et },
    { "ps", LanguageId::ps },
    { "ps_af", LanguageId::ps_af },
    { "fa", LanguageId::fa },
    { "fa_ir", LanguageId::fa_ir },
    { "pl", LanguageId::pl },
    { "pl_pl", LanguageId::pl_pl },
    { "pt", LanguageId::pt },
    { "pt_br", LanguageId::pt_br },
    { "pt_pt", LanguageId::pt_pt },
    { "qps_ploca", LanguageId::qps_ploca },
    { "qps_ploc", LanguageId::qps_ploc },
    { "qps_plocm", LanguageId::qps_plocm },
    { "pa", LanguageId::pa },
    { "pa_arab", LanguageId::pa_arab },
    { "pa_in", LanguageId::pa_in },
    { "pa_arab_pk", LanguageId::pa_arab_pk },
    { "quz", LanguageId::quz },
    { "quz_bo", LanguageId::quz_bo },
    { "quz_ec", LanguageId::quz_ec },
    { "quz_pe", LanguageId::quz_pe },
    { "ro", LanguageId::ro },
    { "ro_md", LanguageId::ro_md },
    { "ro_ro", LanguageId::ro_ro },
    { "rm", LanguageId::rm },
    { "rm_ch", LanguageId::rm_ch },
    { "ru", LanguageId::ru },
    { "ru_md", LanguageId::ru_md },
    { "ru_ru", LanguageId::ru_ru },
    { "sah", LanguageId::sah },
    { "sah_ru", LanguageId::sah_ru },
    { "smn", LanguageId::smn },
    { "smn_fi", LanguageId::smn_fi },
    { "smj", LanguageId::smj },
    { "smj_no", LanguageId::smj_no },
    { "smj_se", LanguageId::smj_se },
    { "se", LanguageId::se },
    { "se_fi", LanguageId::se_fi },
    { "se_no", LanguageId::se_no },
    { "se_se", LanguageId::se_se },
    { "sms", LanguageId::sms },
    { "sms_fi", LanguageId::sms_fi },
    { "sma", LanguageId::sma },
    { "sma_no", LanguageId::sma_no },
    { "sma_se", LanguageId::sma_se },
    { "sa", LanguageId::sa },
    { "sa_in", LanguageId::sa_in },
    { "gd", LanguageId::gd },
    { "gd_gb", LanguageId::gd_gb },
    { "sr_cyrl", LanguageId::sr_cyrl },
    { "sr_cyrl_ba", LanguageId::sr_cyrl_ba },
    { "sr_cyrl_me", LanguageId::sr_cyrl_me },
    { "sr_cyrl_rs", LanguageId::sr_cyrl_rs },
    { "sr_cyrl_cs", LanguageId::sr_cyrl_cs },
    { "sr_latn", LanguageId::sr_latn },
    { "sr", LanguageId::sr },
    { "sr_latn_ba", LanguageId::sr_latn_ba },
    { "sr_latn_me", LanguageId::sr_latn_me },
    { "sr_latn_rs", LanguageId::sr_latn_rs },
    { "sr_latn_cs", LanguageId::sr_latn_cs },
    { "nso", LanguageId::nso },
    { "nso_za", LanguageId::nso_za },
    { "tn", LanguageId::tn },
    { "tn_bw", LanguageId::tn_bw },
    { "tn_za", LanguageId::tn_za },
    { "sd", LanguageId::sd },
    { "sd_arab", LanguageId::sd_arab },
    { "sd_arab_pk", LanguageId::sd_arab_pk },
    { "si", LanguageId::si },
    { "si_lk", LanguageId::si_lk },
    { "sk", LanguageId::sk },
    { "sk_sk", LanguageId::sk_sk },
    { "sl", LanguageId::sl },
    { "sl_si", LanguageId::sl_si },
    { "so", LanguageId::so },
    { "so_so", LanguageId::so_so },
    { "st", LanguageId::st },
    { "st_za", LanguageId::st_za },
    { "es", LanguageId::es },
    { "es_ar", LanguageId::es_ar },
    { "es_ve", LanguageId::es_ve },
    { "es_bo", LanguageId::es_bo },
    { "es_cl", LanguageId::es_cl },
    { "es_co", LanguageId::es_co },
    { "es_cr", LanguageId::es_cr },
    { "es_cu", LanguageId::es_cu },
    { "es_do", LanguageId::es_do },
    { "es_ec", LanguageId::es_ec },
    { "es_sv", LanguageId::es_sv },
    { "es_gt", LanguageId::es_gt },
    { "es_hn", LanguageId::es_hn },
    { "es_419", LanguageId::es_419 },
    { "es_mx", LanguageId::es_mx },
    { "es_ni", LanguageId::es_ni },
    { "es_pa", LanguageId::es_pa },
    { "es_py", LanguageId::es_py },
    { "es_pe", LanguageId::es_pe },
    { "es_pr", LanguageId::es_pr },
    { "es_es_tradnl", LanguageId::es_es_tradnl },
    { "es_es", LanguageId::es_es },
    { "es_us", LanguageId::es_us },
    { "es_uy", LanguageId::es_uy },
    { "sv", LanguageId::sv },
    { "sv_fi", LanguageId::sv_fi },
    { "sv_se", LanguageId::sv_se },
    { "syr", LanguageId::syr },
    { "syr_sy", LanguageId::syr_sy },
    { "tg", LanguageId::tg },
    { "tg_cyrl", LanguageId::tg_cyrl },
    { "tg_cyrl_tj", LanguageId::tg_cyrl_tj },
    { "tzm", LanguageId::tzm },
    { "tzm_latn", LanguageId::tzm_latn },
    { "tzm_latn_dz", LanguageId::tzm_latn_dz },
    { "ta", LanguageId::ta },
    { "ta_in", LanguageId::ta_in },
    { "ta_lk", LanguageId::ta_lk },
    { "tt", LanguageId::tt },
    { "tt_ru", LanguageId::tt_ru },
    { "te", LanguageId::te },
    { "te_in", LanguageId::te_in },
    { "th", LanguageId::th },
    { "th_th", LanguageId::th_th },
    { "bo", LanguageId::bo },
    { "bo_cn", LanguageId::bo_cn },
    { "ti", LanguageId::ti },
    { "ti_er", LanguageId::ti_er },
    { "ti_et", LanguageId::ti_et },
    { "ts", LanguageId::ts },
    { "ts_za", LanguageId::ts_za },
    { "tr", LanguageId::tr },
    { "tr_tr", LanguageId::tr_tr },
    { "tk", LanguageId::tk },
    { "tk_tm", LanguageId::tk_tm },
    { "uk", LanguageId::uk },
    { "uk_ua", LanguageId::uk_ua },
    { "hsb", LanguageId::hsb },
    { "hsb_de", LanguageId::hsb_de },
    { "ur", LanguageId::ur },
    { "ur_in", LanguageId::ur_in },
    { "ur_pk", LanguageId::ur_pk },
    { "ug", LanguageId::ug },
    { "ug_cn", LanguageId::ug_cn },
    { "uz_cyrl", LanguageId::uz_cyrl },
    { "uz_cyrl_uz", LanguageId::uz_cyrl_uz },
    { "uz", LanguageId::uz },
    { "uz_latn", LanguageId::uz_latn },
    { "uz_latn_uz", LanguageId::uz_latn_uz },
    { "ca_es_valencia", LanguageId::ca_es_valencia },
    { "ve", LanguageId::ve },
    { "ve_za", LanguageId::ve_za },
    { "vi", LanguageId::vi },
    { "vi_vn", LanguageId::vi_vn },
    { "cy", LanguageId::cy },
    { "cy_gb", LanguageId::cy_gb },
    { "wo", LanguageId::wo },
    { "wo_sn", LanguageId::wo_sn },
    { "xh", LanguageId::xh },
    { "xh_za", LanguageId::xh_za },
    { "ii", LanguageId::ii },
    { "ii_cn", LanguageId::ii_cn },
    { "yi_001", LanguageId::yi_001 },
    { "yo", LanguageId::yo },
    { "yo_ng", LanguageId::yo_ng },
    { "zu", LanguageId::zu },
    { "zu_za", LanguageId::zu_za },
    { "x_iv_mathan", LanguageId::x_iv_mathan },
};
const size_t language_id_field_name_count = sizeof(language_id_field_names) / sizeof(language_id_field_names[0]);

} // namespace lang
} // namespace rc
