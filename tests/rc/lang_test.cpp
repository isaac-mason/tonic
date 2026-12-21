#include "test.h"

#include <optional>
#include <string>
#include <string_view>

#include "rc/lang.h"

using rc::lang::LanguageId;
using rc::lang::ParseError;
using rc::lang::Parsed;
using rc::lang::TagToIdError;
using rc::lang::tagToId;

namespace {

// The LanguageId field names and values, as the Zig test reads them from @typeInfo.
struct ExpectedLanguageId {
    std::string_view name;
    LanguageId id;
};

const ExpectedLanguageId expected_language_ids[] = {
    {"af", LanguageId::af},
    {"af_za", LanguageId::af_za},
    {"sq", LanguageId::sq},
    {"sq_al", LanguageId::sq_al},
    {"gsw", LanguageId::gsw},
    {"gsw_fr", LanguageId::gsw_fr},
    {"am", LanguageId::am},
    {"am_et", LanguageId::am_et},
    {"ar", LanguageId::ar},
    {"ar_dz", LanguageId::ar_dz},
    {"ar_bh", LanguageId::ar_bh},
    {"ar_eg", LanguageId::ar_eg},
    {"ar_iq", LanguageId::ar_iq},
    {"ar_jo", LanguageId::ar_jo},
    {"ar_kw", LanguageId::ar_kw},
    {"ar_lb", LanguageId::ar_lb},
    {"ar_ly", LanguageId::ar_ly},
    {"ar_ma", LanguageId::ar_ma},
    {"ar_om", LanguageId::ar_om},
    {"ar_qa", LanguageId::ar_qa},
    {"ar_sa", LanguageId::ar_sa},
    {"ar_sy", LanguageId::ar_sy},
    {"ar_tn", LanguageId::ar_tn},
    {"ar_ae", LanguageId::ar_ae},
    {"ar_ye", LanguageId::ar_ye},
    {"hy", LanguageId::hy},
    {"hy_am", LanguageId::hy_am},
    {"as", LanguageId::as},
    {"as_in", LanguageId::as_in},
    {"az_cyrl", LanguageId::az_cyrl},
    {"az_cyrl_az", LanguageId::az_cyrl_az},
    {"az", LanguageId::az},
    {"az_latn", LanguageId::az_latn},
    {"az_latn_az", LanguageId::az_latn_az},
    {"bn", LanguageId::bn},
    {"bn_bd", LanguageId::bn_bd},
    {"bn_in", LanguageId::bn_in},
    {"ba", LanguageId::ba},
    {"ba_ru", LanguageId::ba_ru},
    {"eu", LanguageId::eu},
    {"eu_es", LanguageId::eu_es},
    {"be", LanguageId::be},
    {"be_by", LanguageId::be_by},
    {"bs_cyrl", LanguageId::bs_cyrl},
    {"bs_cyrl_ba", LanguageId::bs_cyrl_ba},
    {"bs_latn", LanguageId::bs_latn},
    {"bs", LanguageId::bs},
    {"bs_latn_ba", LanguageId::bs_latn_ba},
    {"br", LanguageId::br},
    {"br_fr", LanguageId::br_fr},
    {"bg", LanguageId::bg},
    {"bg_bg", LanguageId::bg_bg},
    {"my", LanguageId::my},
    {"my_mm", LanguageId::my_mm},
    {"ca", LanguageId::ca},
    {"ca_es", LanguageId::ca_es},
    {"tzm_arab_ma", LanguageId::tzm_arab_ma},
    {"ku", LanguageId::ku},
    {"ku_arab", LanguageId::ku_arab},
    {"ku_arab_iq", LanguageId::ku_arab_iq},
    {"chr", LanguageId::chr},
    {"chr_cher", LanguageId::chr_cher},
    {"chr_cher_us", LanguageId::chr_cher_us},
    {"zh_hans", LanguageId::zh_hans},
    {"zh", LanguageId::zh},
    {"zh_cn", LanguageId::zh_cn},
    {"zh_sg", LanguageId::zh_sg},
    {"zh_hant", LanguageId::zh_hant},
    {"zh_hk", LanguageId::zh_hk},
    {"zh_mo", LanguageId::zh_mo},
    {"zh_tw", LanguageId::zh_tw},
    {"co", LanguageId::co},
    {"co_fr", LanguageId::co_fr},
    {"hr", LanguageId::hr},
    {"hr_hr", LanguageId::hr_hr},
    {"hr_ba", LanguageId::hr_ba},
    {"cs", LanguageId::cs},
    {"cs_cz", LanguageId::cs_cz},
    {"da", LanguageId::da},
    {"da_dk", LanguageId::da_dk},
    {"prs", LanguageId::prs},
    {"prs_af", LanguageId::prs_af},
    {"dv", LanguageId::dv},
    {"dv_mv", LanguageId::dv_mv},
    {"nl", LanguageId::nl},
    {"nl_be", LanguageId::nl_be},
    {"nl_nl", LanguageId::nl_nl},
    {"dz_bt", LanguageId::dz_bt},
    {"en", LanguageId::en},
    {"en_au", LanguageId::en_au},
    {"en_bz", LanguageId::en_bz},
    {"en_ca", LanguageId::en_ca},
    {"en_029", LanguageId::en_029},
    {"en_hk", LanguageId::en_hk},
    {"en_in", LanguageId::en_in},
    {"en_ie", LanguageId::en_ie},
    {"en_jm", LanguageId::en_jm},
    {"en_my", LanguageId::en_my},
    {"en_nz", LanguageId::en_nz},
    {"en_ph", LanguageId::en_ph},
    {"en_sg", LanguageId::en_sg},
    {"en_za", LanguageId::en_za},
    {"en_tt", LanguageId::en_tt},
    {"en_ae", LanguageId::en_ae},
    {"en_gb", LanguageId::en_gb},
    {"en_us", LanguageId::en_us},
    {"en_zw", LanguageId::en_zw},
    {"et", LanguageId::et},
    {"et_ee", LanguageId::et_ee},
    {"fo", LanguageId::fo},
    {"fo_fo", LanguageId::fo_fo},
    {"fil", LanguageId::fil},
    {"fil_ph", LanguageId::fil_ph},
    {"fi", LanguageId::fi},
    {"fi_fi", LanguageId::fi_fi},
    {"fr", LanguageId::fr},
    {"fr_be", LanguageId::fr_be},
    {"fr_cm", LanguageId::fr_cm},
    {"fr_ca", LanguageId::fr_ca},
    {"fr_029", LanguageId::fr_029},
    {"fr_cd", LanguageId::fr_cd},
    {"fr_ci", LanguageId::fr_ci},
    {"fr_fr", LanguageId::fr_fr},
    {"fr_ht", LanguageId::fr_ht},
    {"fr_lu", LanguageId::fr_lu},
    {"fr_ml", LanguageId::fr_ml},
    {"fr_ma", LanguageId::fr_ma},
    {"fr_mc", LanguageId::fr_mc},
    {"fr_re", LanguageId::fr_re},
    {"fr_sn", LanguageId::fr_sn},
    {"fr_ch", LanguageId::fr_ch},
    {"fy", LanguageId::fy},
    {"fy_nl", LanguageId::fy_nl},
    {"ff", LanguageId::ff},
    {"ff_latn", LanguageId::ff_latn},
    {"ff_ng", LanguageId::ff_ng},
    {"ff_latn_sn", LanguageId::ff_latn_sn},
    {"gl", LanguageId::gl},
    {"gl_es", LanguageId::gl_es},
    {"ka", LanguageId::ka},
    {"ka_ge", LanguageId::ka_ge},
    {"de", LanguageId::de},
    {"de_at", LanguageId::de_at},
    {"de_de", LanguageId::de_de},
    {"de_li", LanguageId::de_li},
    {"de_lu", LanguageId::de_lu},
    {"de_ch", LanguageId::de_ch},
    {"el", LanguageId::el},
    {"el_gr", LanguageId::el_gr},
    {"kl", LanguageId::kl},
    {"kl_gl", LanguageId::kl_gl},
    {"gn", LanguageId::gn},
    {"gn_py", LanguageId::gn_py},
    {"gu", LanguageId::gu},
    {"gu_in", LanguageId::gu_in},
    {"ha", LanguageId::ha},
    {"ha_latn", LanguageId::ha_latn},
    {"ha_latn_ng", LanguageId::ha_latn_ng},
    {"haw", LanguageId::haw},
    {"haw_us", LanguageId::haw_us},
    {"he", LanguageId::he},
    {"he_il", LanguageId::he_il},
    {"hi", LanguageId::hi},
    {"hi_in", LanguageId::hi_in},
    {"hu", LanguageId::hu},
    {"hu_hu", LanguageId::hu_hu},
    {"is", LanguageId::is},
    {"is_is", LanguageId::is_is},
    {"ig", LanguageId::ig},
    {"ig_ng", LanguageId::ig_ng},
    {"id", LanguageId::id},
    {"id_id", LanguageId::id_id},
    {"iu", LanguageId::iu},
    {"iu_latn", LanguageId::iu_latn},
    {"iu_latn_ca", LanguageId::iu_latn_ca},
    {"iu_cans", LanguageId::iu_cans},
    {"iu_cans_ca", LanguageId::iu_cans_ca},
    {"ga", LanguageId::ga},
    {"ga_ie", LanguageId::ga_ie},
    {"it", LanguageId::it},
    {"it_it", LanguageId::it_it},
    {"it_ch", LanguageId::it_ch},
    {"ja", LanguageId::ja},
    {"ja_jp", LanguageId::ja_jp},
    {"kn", LanguageId::kn},
    {"kn_in", LanguageId::kn_in},
    {"kr_latn_ng", LanguageId::kr_latn_ng},
    {"ks", LanguageId::ks},
    {"ks_arab", LanguageId::ks_arab},
    {"ks_deva_in", LanguageId::ks_deva_in},
    {"kk", LanguageId::kk},
    {"kk_kz", LanguageId::kk_kz},
    {"km", LanguageId::km},
    {"km_kh", LanguageId::km_kh},
    {"quc", LanguageId::quc},
    {"quc_latn_gt", LanguageId::quc_latn_gt},
    {"rw", LanguageId::rw},
    {"rw_rw", LanguageId::rw_rw},
    {"sw", LanguageId::sw},
    {"sw_ke", LanguageId::sw_ke},
    {"kok", LanguageId::kok},
    {"kok_in", LanguageId::kok_in},
    {"ko", LanguageId::ko},
    {"ko_kr", LanguageId::ko_kr},
    {"ky", LanguageId::ky},
    {"ky_kg", LanguageId::ky_kg},
    {"lo", LanguageId::lo},
    {"lo_la", LanguageId::lo_la},
    {"la_va", LanguageId::la_va},
    {"lv", LanguageId::lv},
    {"lv_lv", LanguageId::lv_lv},
    {"lt", LanguageId::lt},
    {"lt_lt", LanguageId::lt_lt},
    {"dsb", LanguageId::dsb},
    {"dsb_de", LanguageId::dsb_de},
    {"lb", LanguageId::lb},
    {"lb_lu", LanguageId::lb_lu},
    {"mk", LanguageId::mk},
    {"mk_mk", LanguageId::mk_mk},
    {"ms", LanguageId::ms},
    {"ms_bn", LanguageId::ms_bn},
    {"ms_my", LanguageId::ms_my},
    {"ml", LanguageId::ml},
    {"ml_in", LanguageId::ml_in},
    {"mt", LanguageId::mt},
    {"mt_mt", LanguageId::mt_mt},
    {"mi", LanguageId::mi},
    {"mi_nz", LanguageId::mi_nz},
    {"arn", LanguageId::arn},
    {"arn_cl", LanguageId::arn_cl},
    {"mr", LanguageId::mr},
    {"mr_in", LanguageId::mr_in},
    {"moh", LanguageId::moh},
    {"moh_ca", LanguageId::moh_ca},
    {"mn", LanguageId::mn},
    {"mn_cyrl", LanguageId::mn_cyrl},
    {"mn_mn", LanguageId::mn_mn},
    {"mn_mong", LanguageId::mn_mong},
    {"mn_mong_cn", LanguageId::mn_mong_cn},
    {"mn_mong_mn", LanguageId::mn_mong_mn},
    {"ne", LanguageId::ne},
    {"ne_in", LanguageId::ne_in},
    {"ne_np", LanguageId::ne_np},
    {"no", LanguageId::no},
    {"nb", LanguageId::nb},
    {"nb_no", LanguageId::nb_no},
    {"nn", LanguageId::nn},
    {"nn_no", LanguageId::nn_no},
    {"oc", LanguageId::oc},
    {"oc_fr", LanguageId::oc_fr},
    {"or", LanguageId::or_},
    {"or_in", LanguageId::or_in},
    {"om", LanguageId::om},
    {"om_et", LanguageId::om_et},
    {"ps", LanguageId::ps},
    {"ps_af", LanguageId::ps_af},
    {"fa", LanguageId::fa},
    {"fa_ir", LanguageId::fa_ir},
    {"pl", LanguageId::pl},
    {"pl_pl", LanguageId::pl_pl},
    {"pt", LanguageId::pt},
    {"pt_br", LanguageId::pt_br},
    {"pt_pt", LanguageId::pt_pt},
    {"qps_ploca", LanguageId::qps_ploca},
    {"qps_ploc", LanguageId::qps_ploc},
    {"qps_plocm", LanguageId::qps_plocm},
    {"pa", LanguageId::pa},
    {"pa_arab", LanguageId::pa_arab},
    {"pa_in", LanguageId::pa_in},
    {"pa_arab_pk", LanguageId::pa_arab_pk},
    {"quz", LanguageId::quz},
    {"quz_bo", LanguageId::quz_bo},
    {"quz_ec", LanguageId::quz_ec},
    {"quz_pe", LanguageId::quz_pe},
    {"ro", LanguageId::ro},
    {"ro_md", LanguageId::ro_md},
    {"ro_ro", LanguageId::ro_ro},
    {"rm", LanguageId::rm},
    {"rm_ch", LanguageId::rm_ch},
    {"ru", LanguageId::ru},
    {"ru_md", LanguageId::ru_md},
    {"ru_ru", LanguageId::ru_ru},
    {"sah", LanguageId::sah},
    {"sah_ru", LanguageId::sah_ru},
    {"smn", LanguageId::smn},
    {"smn_fi", LanguageId::smn_fi},
    {"smj", LanguageId::smj},
    {"smj_no", LanguageId::smj_no},
    {"smj_se", LanguageId::smj_se},
    {"se", LanguageId::se},
    {"se_fi", LanguageId::se_fi},
    {"se_no", LanguageId::se_no},
    {"se_se", LanguageId::se_se},
    {"sms", LanguageId::sms},
    {"sms_fi", LanguageId::sms_fi},
    {"sma", LanguageId::sma},
    {"sma_no", LanguageId::sma_no},
    {"sma_se", LanguageId::sma_se},
    {"sa", LanguageId::sa},
    {"sa_in", LanguageId::sa_in},
    {"gd", LanguageId::gd},
    {"gd_gb", LanguageId::gd_gb},
    {"sr_cyrl", LanguageId::sr_cyrl},
    {"sr_cyrl_ba", LanguageId::sr_cyrl_ba},
    {"sr_cyrl_me", LanguageId::sr_cyrl_me},
    {"sr_cyrl_rs", LanguageId::sr_cyrl_rs},
    {"sr_cyrl_cs", LanguageId::sr_cyrl_cs},
    {"sr_latn", LanguageId::sr_latn},
    {"sr", LanguageId::sr},
    {"sr_latn_ba", LanguageId::sr_latn_ba},
    {"sr_latn_me", LanguageId::sr_latn_me},
    {"sr_latn_rs", LanguageId::sr_latn_rs},
    {"sr_latn_cs", LanguageId::sr_latn_cs},
    {"nso", LanguageId::nso},
    {"nso_za", LanguageId::nso_za},
    {"tn", LanguageId::tn},
    {"tn_bw", LanguageId::tn_bw},
    {"tn_za", LanguageId::tn_za},
    {"sd", LanguageId::sd},
    {"sd_arab", LanguageId::sd_arab},
    {"sd_arab_pk", LanguageId::sd_arab_pk},
    {"si", LanguageId::si},
    {"si_lk", LanguageId::si_lk},
    {"sk", LanguageId::sk},
    {"sk_sk", LanguageId::sk_sk},
    {"sl", LanguageId::sl},
    {"sl_si", LanguageId::sl_si},
    {"so", LanguageId::so},
    {"so_so", LanguageId::so_so},
    {"st", LanguageId::st},
    {"st_za", LanguageId::st_za},
    {"es", LanguageId::es},
    {"es_ar", LanguageId::es_ar},
    {"es_ve", LanguageId::es_ve},
    {"es_bo", LanguageId::es_bo},
    {"es_cl", LanguageId::es_cl},
    {"es_co", LanguageId::es_co},
    {"es_cr", LanguageId::es_cr},
    {"es_cu", LanguageId::es_cu},
    {"es_do", LanguageId::es_do},
    {"es_ec", LanguageId::es_ec},
    {"es_sv", LanguageId::es_sv},
    {"es_gt", LanguageId::es_gt},
    {"es_hn", LanguageId::es_hn},
    {"es_419", LanguageId::es_419},
    {"es_mx", LanguageId::es_mx},
    {"es_ni", LanguageId::es_ni},
    {"es_pa", LanguageId::es_pa},
    {"es_py", LanguageId::es_py},
    {"es_pe", LanguageId::es_pe},
    {"es_pr", LanguageId::es_pr},
    {"es_es_tradnl", LanguageId::es_es_tradnl},
    {"es_es", LanguageId::es_es},
    {"es_us", LanguageId::es_us},
    {"es_uy", LanguageId::es_uy},
    {"sv", LanguageId::sv},
    {"sv_fi", LanguageId::sv_fi},
    {"sv_se", LanguageId::sv_se},
    {"syr", LanguageId::syr},
    {"syr_sy", LanguageId::syr_sy},
    {"tg", LanguageId::tg},
    {"tg_cyrl", LanguageId::tg_cyrl},
    {"tg_cyrl_tj", LanguageId::tg_cyrl_tj},
    {"tzm", LanguageId::tzm},
    {"tzm_latn", LanguageId::tzm_latn},
    {"tzm_latn_dz", LanguageId::tzm_latn_dz},
    {"ta", LanguageId::ta},
    {"ta_in", LanguageId::ta_in},
    {"ta_lk", LanguageId::ta_lk},
    {"tt", LanguageId::tt},
    {"tt_ru", LanguageId::tt_ru},
    {"te", LanguageId::te},
    {"te_in", LanguageId::te_in},
    {"th", LanguageId::th},
    {"th_th", LanguageId::th_th},
    {"bo", LanguageId::bo},
    {"bo_cn", LanguageId::bo_cn},
    {"ti", LanguageId::ti},
    {"ti_er", LanguageId::ti_er},
    {"ti_et", LanguageId::ti_et},
    {"ts", LanguageId::ts},
    {"ts_za", LanguageId::ts_za},
    {"tr", LanguageId::tr},
    {"tr_tr", LanguageId::tr_tr},
    {"tk", LanguageId::tk},
    {"tk_tm", LanguageId::tk_tm},
    {"uk", LanguageId::uk},
    {"uk_ua", LanguageId::uk_ua},
    {"hsb", LanguageId::hsb},
    {"hsb_de", LanguageId::hsb_de},
    {"ur", LanguageId::ur},
    {"ur_in", LanguageId::ur_in},
    {"ur_pk", LanguageId::ur_pk},
    {"ug", LanguageId::ug},
    {"ug_cn", LanguageId::ug_cn},
    {"uz_cyrl", LanguageId::uz_cyrl},
    {"uz_cyrl_uz", LanguageId::uz_cyrl_uz},
    {"uz", LanguageId::uz},
    {"uz_latn", LanguageId::uz_latn},
    {"uz_latn_uz", LanguageId::uz_latn_uz},
    {"ca_es_valencia", LanguageId::ca_es_valencia},
    {"ve", LanguageId::ve},
    {"ve_za", LanguageId::ve_za},
    {"vi", LanguageId::vi},
    {"vi_vn", LanguageId::vi_vn},
    {"cy", LanguageId::cy},
    {"cy_gb", LanguageId::cy_gb},
    {"wo", LanguageId::wo},
    {"wo_sn", LanguageId::wo_sn},
    {"xh", LanguageId::xh},
    {"xh_za", LanguageId::xh_za},
    {"ii", LanguageId::ii},
    {"ii_cn", LanguageId::ii_cn},
    {"yi_001", LanguageId::yi_001},
    {"yo", LanguageId::yo},
    {"yo_ng", LanguageId::yo_ng},
    {"zu", LanguageId::zu},
    {"zu_za", LanguageId::zu_za},
    {"x_iv_mathan", LanguageId::x_iv_mathan},
};
const size_t expected_language_id_count = sizeof(expected_language_ids) / sizeof(expected_language_ids[0]);

const Parsed expected_valid_alternate_sorts[] = {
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
const size_t expected_valid_alternate_sort_count = sizeof(expected_valid_alternate_sorts) / sizeof(expected_valid_alternate_sorts[0]);

} // namespace

TEST("exhaustive tagToId") {
    for (size_t i = 0; i < expected_language_id_count; i++) {
        const ExpectedLanguageId &field = expected_language_ids[i];
        std::optional<LanguageId> id;
        TagToIdError err = tagToId(field.name, id);
        EXPECT_EQ(TagToIdError::Ok, err);
        EXPECT_EQ(true, id.has_value());
        if (id.has_value()) EXPECT_EQ(field.id, *id);
    }
    for (size_t i = 0; i < expected_valid_alternate_sort_count; i++) {
        const Parsed &parsed_sort = expected_valid_alternate_sorts[i];
        std::string tag;
        tag += parsed_sort.language_code;
        tag += "-";
        tag += parsed_sort.country_code.value();
        tag += "-";
        tag += parsed_sort.suffix.value();
        std::string expected_field_name;
        expected_field_name += parsed_sort.language_code;
        expected_field_name += "_";
        expected_field_name += parsed_sort.country_code.value();
        bool found = false;
        LanguageId expected{};
        for (size_t j = 0; j < expected_language_id_count; j++) {
            if (expected_language_ids[j].name == expected_field_name) {
                expected = expected_language_ids[j].id;
                found = true;
                break;
            }
        }
        EXPECT_EQ(true, found);
        std::optional<LanguageId> id;
        TagToIdError err = tagToId(tag, id);
        EXPECT_EQ(TagToIdError::Ok, err);
        EXPECT_EQ(true, id.has_value());
        if (id.has_value()) EXPECT_EQ(expected, *id);
    }
}

TEST("parse") {
    {
        Parsed expected{};
        expected.language_code = "en";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("en", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "en";
        expected.country_code = "us";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("en-us", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "en";
        expected.suffix = "123";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("en-123", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "en";
        expected.suffix = "123";
        expected.multiple_suffixes = true;
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("en-123-blah", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "en";
        expected.country_code = "us";
        expected.suffix = "123";
        expected.multiple_suffixes = true;
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("en-us_123-blah", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "eng";
        expected.script_tag = "Latn";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("eng-Latn", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "eng";
        expected.script_tag = "Latn";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("eng-Latn", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "ff";
        expected.script_tag = "Latn";
        expected.country_code = "NG";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("ff-Latn-NG", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "qps";
        expected.suffix = "Plocm";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("qps-Plocm", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "qps";
        expected.suffix = "ploca";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("qps-ploca", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "x";
        expected.country_code = "IV";
        expected.suffix = "mathan";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("x-IV-mathan", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "a";
        expected.suffix = "a";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("a-a", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "a";
        expected.suffix = "000";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("a-000", actual));
        EXPECT_EQ(expected, actual);
    }
    {
        Parsed expected{};
        expected.language_code = "a";
        expected.suffix = "00000000";
        Parsed actual{};
        EXPECT_EQ(ParseError::Ok, rc::lang::parse("a-00000000", actual));
        EXPECT_EQ(expected, actual);
    }
    // suffix not allowed if script tag is present without country code
    {
        Parsed actual{};
        EXPECT_EQ(ParseError::InvalidLanguageTag, rc::lang::parse("eng-Latn-suffix", actual));
    }
    // suffix must be 3 numeric digits if neither script tag nor country code is present
    {
        Parsed actual{};
        EXPECT_EQ(ParseError::InvalidLanguageTag, rc::lang::parse("eng-suffix", actual));
    }
    {
        Parsed actual{};
        EXPECT_EQ(ParseError::InvalidLanguageTag, rc::lang::parse("en-plocm", actual));
    }
    // 1-len lang code is not allowed if it's the only part
    {
        Parsed actual{};
        EXPECT_EQ(ParseError::InvalidLanguageTag, rc::lang::parse("e", actual));
    }
}

TEST("parseInt") {
    uint16_t result = 0;
    EXPECT_EQ(rc::lang::ParseIntError::Ok, rc::lang::parseInt("16", result));
    EXPECT_EQ(static_cast<uint16_t>(0x16), result);
    EXPECT_EQ(rc::lang::ParseIntError::Ok, rc::lang::parseInt("0x1A", result));
    EXPECT_EQ(static_cast<uint16_t>(0x1a), result);
    EXPECT_EQ(rc::lang::ParseIntError::Ok, rc::lang::parseInt("0x1Azzzz", result));
    EXPECT_EQ(static_cast<uint16_t>(0x1a), result);
    EXPECT_EQ(rc::lang::ParseIntError::Ok, rc::lang::parseInt("-1", result));
    EXPECT_EQ(static_cast<uint16_t>(0xffff), result);
    EXPECT_EQ(rc::lang::ParseIntError::Ok, rc::lang::parseInt("-0x16", result));
    EXPECT_EQ(static_cast<uint16_t>(0xffea), result);
    EXPECT_EQ(rc::lang::ParseIntError::Ok, rc::lang::parseInt("0o100", result));
    EXPECT_EQ(static_cast<uint16_t>(0x0), result);
    EXPECT_EQ(rc::lang::ParseIntError::Ok, rc::lang::parseInt("10001", result));
    EXPECT_EQ(static_cast<uint16_t>(0x1), result);
    EXPECT_EQ(rc::lang::ParseIntError::InvalidLanguageId, rc::lang::parseInt("--1", result));
    EXPECT_EQ(rc::lang::ParseIntError::InvalidLanguageId, rc::lang::parseInt("0xha", result));
    EXPECT_EQ(rc::lang::ParseIntError::InvalidLanguageId, rc::lang::parseInt("¹", result));
    EXPECT_EQ(rc::lang::ParseIntError::InvalidLanguageId, rc::lang::parseInt("~1", result));
}

TEST("tagToId") {
    std::optional<LanguageId> id;
    EXPECT_EQ(TagToIdError::Ok, tagToId("ar-ae", id));
    EXPECT_EQ(true, id.has_value());
    if (id.has_value()) EXPECT_EQ(LanguageId::ar_ae, *id);
    EXPECT_EQ(TagToIdError::Ok, tagToId("AR_AE", id));
    EXPECT_EQ(true, id.has_value());
    if (id.has_value()) EXPECT_EQ(LanguageId::ar_ae, *id);
    EXPECT_EQ(TagToIdError::Ok, tagToId("ff-ng", id));
    EXPECT_EQ(true, id.has_value());
    if (id.has_value()) EXPECT_EQ(LanguageId::ff_ng, *id);
    // Special case
    EXPECT_EQ(TagToIdError::Ok, tagToId("ff-Latn-NG", id));
    EXPECT_EQ(true, id.has_value());
    if (id.has_value()) EXPECT_EQ(LanguageId::ff_ng, *id);
}
