# Generates render_tokens.h from spec/render/tokens.json using CMake's
# built-in string(JSON ...) commands, requiring no extra build tools.
#
# Usage:
#   cmake -DTOKENS_JSON=... -DOUT_HEADER=... -P cmake/GenerateRenderTokens.cmake

if(NOT DEFINED TOKENS_JSON OR NOT DEFINED OUT_HEADER)
    message(FATAL_ERROR "TOKENS_JSON and OUT_HEADER must be defined")
endif()

file(READ "${TOKENS_JSON}" JSON_TEXT)

function(json_req out_var)
    string(JSON val ERROR_VARIABLE err GET "${JSON_TEXT}" ${ARGN})
    if(err)
        message(FATAL_ERROR "tokens.json missing key [${ARGN}]: ${err}")
    endif()
    set(${out_var} "${val}" PARENT_SCOPE)
endfunction()

function(json_opt out_var default_val)
    string(JSON val ERROR_VARIABLE err GET "${JSON_TEXT}" ${ARGN})
    if(err)
        set(${out_var} "${default_val}" PARENT_SCOPE)
    else()
        set(${out_var} "${val}" PARENT_SCOPE)
    endif()
endfunction()

function(hex_to_rgb_init out_var hex_str)
    string(REGEX MATCH "^#([0-9a-fA-F][0-9a-fA-F])([0-9a-fA-F][0-9a-fA-F])([0-9a-fA-F][0-9a-fA-F])$" m "${hex_str}")
    if(NOT m)
        message(FATAL_ERROR "Invalid hex color '${hex_str}'")
    endif()
    set(${out_var} "{0x${CMAKE_MATCH_1}, 0x${CMAKE_MATCH_2}, 0x${CMAKE_MATCH_3}}" PARENT_SCOPE)
endfunction()

function(color_token_enum out_var name)
    if(name STREQUAL "canvas")
        set(e "ColorId::Canvas")
    elseif(name STREQUAL "surface")
        set(e "ColorId::Surface")
    elseif(name STREQUAL "sunken")
        set(e "ColorId::Sunken")
    elseif(name STREQUAL "ink")
        set(e "ColorId::Ink")
    elseif(name STREQUAL "ink-2")
        set(e "ColorId::Ink2")
    elseif(name STREQUAL "muted")
        set(e "ColorId::Muted")
    elseif(name STREQUAL "faint")
        set(e "ColorId::Faint")
    elseif(name STREQUAL "line")
        set(e "ColorId::Line")
    elseif(name STREQUAL "hover")
        set(e "ColorId::Hover")
    elseif(name STREQUAL "ivy")
        set(e "ColorId::Ivy")
    elseif(name STREQUAL "ivy-hover")
        set(e "ColorId::IvyHover")
    elseif(name STREQUAL "ivy-soft")
        set(e "ColorId::IvySoft")
    elseif(name STREQUAL "on-ivy")
        set(e "ColorId::OnIvy")
    elseif(name STREQUAL "ivy-ink")
        set(e "ColorId::IvyInk")
    elseif(name STREQUAL "warn")
        set(e "ColorId::Warn")
    elseif(name STREQUAL "warn-ink")
        set(e "ColorId::WarnInk")
    elseif(name STREQUAL "warn-soft")
        set(e "ColorId::WarnSoft")
    elseif(name STREQUAL "danger")
        set(e "ColorId::Danger")
    elseif(name STREQUAL "danger-soft")
        set(e "ColorId::DangerSoft")
    elseif(name STREQUAL "ok")
        set(e "ColorId::Ok")
    elseif(name STREQUAL "code-bg")
        set(e "ColorId::CodeBg")
    else()
        message(FATAL_ERROR "Unknown color token '${name}'")
    endif()
    set(${out_var} "${e}" PARENT_SCOPE)
endfunction()

function(color_ref_expr out_var spec_str)
    if(spec_str STREQUAL "transparent")
        set(${out_var} "ColorRef{ColorId::Transparent, 0.0f, {0, 0, 0}}" PARENT_SCOPE)
        return()
    endif()
    if(spec_str MATCHES "^#([0-9a-fA-F][0-9a-fA-F])([0-9a-fA-F][0-9a-fA-F])([0-9a-fA-F][0-9a-fA-F])$")
        set(${out_var} "ColorRef{ColorId::Fixed, 1.0f, {0x${CMAKE_MATCH_1}, 0x${CMAKE_MATCH_2}, 0x${CMAKE_MATCH_3}}}" PARENT_SCOPE)
        return()
    endif()
    if(spec_str MATCHES "^([a-z0-9-]+)/([0-9.]+)$")
        color_token_enum(cid "${CMAKE_MATCH_1}")
        set(${out_var} "ColorRef{${cid}, ${CMAKE_MATCH_2}f, {0, 0, 0}}" PARENT_SCOPE)
        return()
    endif()
    color_token_enum(cid "${spec_str}")
    set(${out_var} "ColorRef{${cid}, 1.0f, {0, 0, 0}}" PARENT_SCOPE)
endfunction()

function(length_expr out_var raw_val)
    if(raw_val STREQUAL "__UNSET__")
        set(${out_var} "Length{0.0, LengthUnit::Px, false}" PARENT_SCOPE)
        return()
    endif()
    if(raw_val MATCHES "^(-?[0-9]+(\\.[0-9]+)?)em$")
        set(${out_var} "Length{${CMAKE_MATCH_1}, LengthUnit::Em, true}" PARENT_SCOPE)
        return()
    endif()
    if(raw_val MATCHES "^(-?[0-9]+(\\.[0-9]+)?)vh$")
        set(${out_var} "Length{${CMAKE_MATCH_1}, LengthUnit::Vh, true}" PARENT_SCOPE)
        return()
    endif()
    if(raw_val MATCHES "^(-?[0-9]+(\\.[0-9]+)?)px$")
        set(${out_var} "Length{${CMAKE_MATCH_1}, LengthUnit::Px, true}" PARENT_SCOPE)
        return()
    endif()
    set(${out_var} "Length{${raw_val}, LengthUnit::Px, true}" PARENT_SCOPE)
endfunction()

function(font_role_expr out_var name)
    if(name STREQUAL "__UNSET__" OR name STREQUAL "")
        set(${out_var} "FontRole::Inherit" PARENT_SCOPE)
    elseif(name STREQUAL "sans")
        set(${out_var} "FontRole::Sans" PARENT_SCOPE)
    elseif(name STREQUAL "serif")
        set(${out_var} "FontRole::Serif" PARENT_SCOPE)
    elseif(name STREQUAL "mono")
        set(${out_var} "FontRole::Mono" PARENT_SCOPE)
    else()
        message(FATAL_ERROR "Unknown font role '${name}'")
    endif()
endfunction()

function(bool_expr out_var val)
    if(val STREQUAL "ON" OR val STREQUAL "true" OR val STREQUAL "TRUE" OR val STREQUAL "1")
        set(${out_var} "true" PARENT_SCOPE)
    else()
        set(${out_var} "false" PARENT_SCOPE)
    endif()
endfunction()

function(emit_palette out_var theme)
    set(keys canvas surface sunken ink ink-2 muted faint line hover ivy ivy-hover ivy-soft on-ivy ivy-ink warn warn-ink warn-soft danger danger-soft ok code-bg)
    set(items "")
    foreach(k IN LISTS keys)
        json_req(hex color "${theme}" "${k}")
        hex_to_rgb_init(rgb "${hex}")
        list(APPEND items "    ${rgb}")
    endforeach()
    string(JOIN ",\n" body ${items})
    set(${out_var} "${body}" PARENT_SCOPE)
endfunction()

function(emit_font_stack out_var role)
    string(JSON len LENGTH "${JSON_TEXT}" font "${role}")
    math(EXPR last "${len} - 1")
    set(items "")
    foreach(i RANGE 0 ${last})
        json_req(fam font "${role}" ${i})
        string(REPLACE "\\" "\\\\" fam "${fam}")
        string(REPLACE "\"" "\\\"" fam "${fam}")
        list(APPEND items "\"${fam}\"")
    endforeach()
    string(JOIN ", " joined ${items})
    set(${out_var} "inline constexpr std::array<const char *, ${len}> kFont${role} = {${joined}};" PARENT_SCOPE)
endfunction()

function(emit_heading out_var level var_name)
    json_opt(h_font "__UNSET__" prose heading "${level}" font)
    json_opt(h_weight "0" prose heading "${level}" weight)
    json_opt(h_size "__UNSET__" prose heading "${level}" size)
    json_opt(h_lh "0.0" prose heading "${level}" lineHeight)
    json_opt(h_before "__UNSET__" prose heading "${level}" before)
    json_opt(h_after "__UNSET__" prose heading "${level}" after)
    if(NOT var_name STREQUAL "")
        json_opt(v_font "${h_font}" variant "${var_name}" heading "${level}" font)
        json_opt(v_weight "${h_weight}" variant "${var_name}" heading "${level}" weight)
        json_opt(v_size "${h_size}" variant "${var_name}" heading "${level}" size)
        json_opt(v_lh "${h_lh}" variant "${var_name}" heading "${level}" lineHeight)
        json_opt(v_before "${h_before}" variant "${var_name}" heading "${level}" before)
        json_opt(v_after "${h_after}" variant "${var_name}" heading "${level}" after)
        set(h_font "${v_font}")
        set(h_weight "${v_weight}")
        set(h_size "${v_size}")
        set(h_lh "${v_lh}")
        set(h_before "${v_before}")
        set(h_after "${v_after}")
    endif()
    font_role_expr(fe "${h_font}")
    length_expr(se "${h_size}")
    length_expr(be "${h_before}")
    length_expr(ae "${h_after}")
    set(${out_var} "        HeadingSpec{${fe}, ${h_weight}, ${se}, ${h_lh}, ${be}, ${ae}}" PARENT_SCOPE)
endfunction()

function(emit_prose out_var struct_name var_name)
    # base
    json_req(b_font prose base font)
    json_req(b_size prose base size)
    json_req(b_lh prose base lineHeight)
    json_req(b_color prose base color)
    if(NOT var_name STREQUAL "")
        json_opt(b_font "${b_font}" variant "${var_name}" base font)
        json_opt(b_size "${b_size}" variant "${var_name}" base size)
        json_opt(b_lh "${b_lh}" variant "${var_name}" base lineHeight)
        json_opt(b_color "${b_color}" variant "${var_name}" base color)
    endif()
    font_role_expr(b_font_e "${b_font}")
    color_ref_expr(b_color_e "${b_color}")

    # headings
    set(h_items "")
    foreach(lvl RANGE 1 6)
        emit_heading(he "${lvl}" "${var_name}")
        list(APPEND h_items "${he}")
    endforeach()
    string(JOIN ",\n" h_body ${h_items})

    # paragraph
    json_req(p_before prose paragraph before)
    json_req(p_after prose paragraph after)
    if(NOT var_name STREQUAL "")
        json_opt(p_before "${p_before}" variant "${var_name}" paragraph before)
        json_opt(p_after "${p_after}" variant "${var_name}" paragraph after)
    endif()
    length_expr(p_before_e "${p_before}")
    length_expr(p_after_e "${p_after}")

    # list
    json_req(l_before prose list before)
    json_req(l_after prose list after)
    json_req(l_indent prose list indent)
    json_req(l_itemGap prose list itemGap)
    json_req(l_nBefore prose list nestedBefore)
    json_req(l_nAfter prose list nestedAfter)
    json_req(l_marker prose list marker)
    length_expr(l_before_e "${l_before}")
    length_expr(l_after_e "${l_after}")
    length_expr(l_indent_e "${l_indent}")
    length_expr(l_itemGap_e "${l_itemGap}")
    length_expr(l_nBefore_e "${l_nBefore}")
    length_expr(l_nAfter_e "${l_nAfter}")
    color_ref_expr(l_marker_e "${l_marker}")

    # task
    json_req(t_box prose task box)
    json_req(t_boxTop prose task boxTop)
    json_req(t_radius prose task radius)
    json_req(t_border prose task border)
    json_req(t_borderColor prose task borderColor)
    json_req(t_checked prose task checked)
    json_req(t_check prose task check)
    json_req(t_gap prose task gap)
    json_req(t_doneColor prose task doneColor)
    json_req(t_doneStrike prose task doneStrike)
    length_expr(t_box_e "${t_box}")
    length_expr(t_boxTop_e "${t_boxTop}")
    length_expr(t_radius_e "${t_radius}")
    length_expr(t_border_e "${t_border}")
    color_ref_expr(t_borderColor_e "${t_borderColor}")
    color_ref_expr(t_checked_e "${t_checked}")
    color_ref_expr(t_check_e "${t_check}")
    length_expr(t_gap_e "${t_gap}")
    color_ref_expr(t_doneColor_e "${t_doneColor}")
    bool_expr(t_doneStrike_e "${t_doneStrike}")

    # link
    json_req(a_color prose link color)
    json_req(a_under prose link underline)
    json_req(a_hover prose link hoverUnderline)
    json_req(a_thick prose link thickness)
    json_req(a_off prose link offset)
    color_ref_expr(a_color_e "${a_color}")
    color_ref_expr(a_under_e "${a_under}")
    color_ref_expr(a_hover_e "${a_hover}")
    length_expr(a_thick_e "${a_thick}")
    length_expr(a_off_e "${a_off}")

    # wikiMissing
    json_req(wm_color prose wikiMissing color)
    json_req(wm_style prose wikiMissing style)
    color_ref_expr(wm_color_e "${wm_color}")
    if(wm_style STREQUAL "dashed")
        set(wm_dashed "true")
    else()
        set(wm_dashed "false")
    endif()

    # strong
    json_req(st_weight prose strong weight)

    # inlineCode
    json_req(ic_font prose inlineCode font)
    json_req(ic_size prose inlineCode size)
    json_req(ic_bg prose inlineCode background)
    json_req(ic_rad prose inlineCode radius)
    json_req(ic_px prose inlineCode padX)
    json_req(ic_py prose inlineCode padY)
    font_role_expr(ic_font_e "${ic_font}")
    length_expr(ic_size_e "${ic_size}")
    color_ref_expr(ic_bg_e "${ic_bg}")
    length_expr(ic_rad_e "${ic_rad}")
    length_expr(ic_px_e "${ic_px}")
    length_expr(ic_py_e "${ic_py}")

    # codeBlock
    json_req(cb_font prose codeBlock font)
    json_req(cb_size prose codeBlock size)
    json_req(cb_lh prose codeBlock lineHeight)
    json_req(cb_bg prose codeBlock background)
    json_req(cb_rad prose codeBlock radius)
    json_req(cb_px prose codeBlock padX)
    json_req(cb_py prose codeBlock padY)
    json_req(cb_before prose codeBlock before)
    json_req(cb_after prose codeBlock after)
    font_role_expr(cb_font_e "${cb_font}")
    length_expr(cb_size_e "${cb_size}")
    color_ref_expr(cb_bg_e "${cb_bg}")
    length_expr(cb_rad_e "${cb_rad}")
    length_expr(cb_px_e "${cb_px}")
    length_expr(cb_py_e "${cb_py}")
    length_expr(cb_before_e "${cb_before}")
    length_expr(cb_after_e "${cb_after}")

    # blockquote
    json_req(q_font prose blockquote font)
    json_req(q_color prose blockquote color)
    json_req(q_bar prose blockquote bar)
    json_req(q_barColor prose blockquote barColor)
    json_req(q_padLeft prose blockquote padLeft)
    json_req(q_before prose blockquote before)
    json_req(q_after prose blockquote after)
    font_role_expr(q_font_e "${q_font}")
    color_ref_expr(q_color_e "${q_color}")
    length_expr(q_bar_e "${q_bar}")
    color_ref_expr(q_barColor_e "${q_barColor}")
    length_expr(q_padLeft_e "${q_padLeft}")
    length_expr(q_before_e "${q_before}")
    length_expr(q_after_e "${q_after}")

    # rule
    json_req(r_h prose rule height)
    json_req(r_color prose rule color)
    json_req(r_before prose rule before)
    json_req(r_after prose rule after)
    length_expr(r_h_e "${r_h}")
    color_ref_expr(r_color_e "${r_color}")
    length_expr(r_before_e "${r_before}")
    length_expr(r_after_e "${r_after}")

    # image
    json_req(im_rad prose image radius)
    json_req(im_mh prose image maxHeight)
    json_req(im_before prose image before)
    json_req(im_after prose image after)
    json_req(im_ph prose image placeholder)
    json_req(im_phH prose image placeholderHeight)
    length_expr(im_rad_e "${im_rad}")
    length_expr(im_mh_e "${im_mh}")
    length_expr(im_before_e "${im_before}")
    length_expr(im_after_e "${im_after}")
    color_ref_expr(im_ph_e "${im_ph}")
    length_expr(im_phH_e "${im_phH}")

    # table
    json_req(tb_size prose table size)
    json_req(tb_lh prose table lineHeight)
    json_req(tb_before prose table before)
    json_req(tb_after prose table after)
    json_req(tb_px prose table padX)
    json_req(tb_py prose table padY)
    json_req(tb_border prose table border)
    json_req(tb_bColor prose table borderColor)
    json_req(tb_hWeight prose table headWeight)
    json_req(tb_hColor prose table headColor)
    json_req(tb_hBg prose table headBackground)
    length_expr(tb_size_e "${tb_size}")
    length_expr(tb_before_e "${tb_before}")
    length_expr(tb_after_e "${tb_after}")
    length_expr(tb_px_e "${tb_px}")
    length_expr(tb_py_e "${tb_py}")
    length_expr(tb_border_e "${tb_border}")
    color_ref_expr(tb_bColor_e "${tb_bColor}")
    color_ref_expr(tb_hColor_e "${tb_hColor}")
    color_ref_expr(tb_hBg_e "${tb_hBg}")

    # mark
    json_req(m_bg prose mark background)
    json_req(m_rad prose mark radius)
    json_req(m_px prose mark padX)
    color_ref_expr(m_bg_e "${m_bg}")
    length_expr(m_rad_e "${m_rad}")
    length_expr(m_px_e "${m_px}")

    # fileCard
    json_req(fc_size prose fileCard size)
    json_req(fc_bg prose fileCard background)
    json_req(fc_color prose fileCard color)
    json_req(fc_rad prose fileCard radius)
    json_req(fc_px prose fileCard padX)
    json_req(fc_py prose fileCard padY)
    json_req(fc_gap prose fileCard gap)
    json_req(fc_before prose fileCard before)
    json_req(fc_after prose fileCard after)
    length_expr(fc_size_e "${fc_size}")
    color_ref_expr(fc_bg_e "${fc_bg}")
    color_ref_expr(fc_color_e "${fc_color}")
    length_expr(fc_rad_e "${fc_rad}")
    length_expr(fc_px_e "${fc_px}")
    length_expr(fc_py_e "${fc_py}")
    length_expr(fc_gap_e "${fc_gap}")
    length_expr(fc_before_e "${fc_before}")
    length_expr(fc_after_e "${fc_after}")

    # due
    json_req(d_size prose due size)
    json_req(d_lh prose due lineHeight)
    json_req(d_px prose due padX)
    json_req(d_ml prose due marginLeft)
    json_req(d_rad prose due radius)
    length_expr(d_size_e "${d_size}")
    length_expr(d_px_e "${d_px}")
    length_expr(d_ml_e "${d_ml}")
    length_expr(d_rad_e "${d_rad}")
    foreach(st normal today over repeat done)
        json_req(dc prose due "${st}" color)
        json_req(db prose due "${st}" background)
        color_ref_expr(dc_e "${dc}")
        color_ref_expr(db_e "${db}")
        set(due_${st}_e "DueStyle{${dc_e}, ${db_e}}")
    endforeach()

    # properties
    json_req(pr_before prose properties before)
    json_req(pr_after prose properties after)
    json_req(pr_size prose properties size)
    json_req(pr_bg prose properties background)
    json_req(pr_rad prose properties radius)
    json_req(pr_px prose properties padX)
    json_req(pr_py prose properties padY)
    json_req(pr_rg prose properties rowGap)
    json_req(pr_kmw prose properties keyMinWidth)
    json_req(pr_kc prose properties keyColor)
    json_req(pr_kg prose properties keyGap)
    length_expr(pr_before_e "${pr_before}")
    length_expr(pr_after_e "${pr_after}")
    length_expr(pr_size_e "${pr_size}")
    color_ref_expr(pr_bg_e "${pr_bg}")
    length_expr(pr_rad_e "${pr_rad}")
    length_expr(pr_px_e "${pr_px}")
    length_expr(pr_py_e "${pr_py}")
    length_expr(pr_rg_e "${pr_rg}")
    length_expr(pr_kmw_e "${pr_kmw}")
    color_ref_expr(pr_kc_e "${pr_kc}")
    length_expr(pr_kg_e "${pr_kg}")

    # notice & selection
    json_req(n_size prose notice size)
    json_req(n_color prose notice color)
    json_req(sel_color prose selection)
    length_expr(n_size_e "${n_size}")
    color_ref_expr(n_color_e "${n_color}")
    color_ref_expr(sel_color_e "${sel_color}")

    set(block "inline constexpr ProseSpec ${struct_name} = {
    BaseSpec{${b_font_e}, ${b_size}, ${b_lh}, ${b_color_e}},
    std::array<HeadingSpec, 6>{{
${h_body}
    }},
    SpacingSpec{${p_before_e}, ${p_after_e}},
    ListSpec{${l_before_e}, ${l_after_e}, ${l_indent_e}, ${l_itemGap_e}, ${l_nBefore_e}, ${l_nAfter_e}, ${l_marker_e}},
    TaskSpec{${t_box_e}, ${t_boxTop_e}, ${t_radius_e}, ${t_border_e}, ${t_borderColor_e}, ${t_checked_e}, ${t_check_e}, ${t_gap_e}, ${t_doneColor_e}, ${t_doneStrike_e}},
    LinkSpec{${a_color_e}, ${a_under_e}, ${a_hover_e}, ${a_thick_e}, ${a_off_e}},
    WikiMissingSpec{${wm_color_e}, ${wm_dashed}},
    StrongSpec{${st_weight}},
    InlineCodeSpec{${ic_font_e}, ${ic_size_e}, ${ic_bg_e}, ${ic_rad_e}, ${ic_px_e}, ${ic_py_e}},
    CodeBlockSpec{${cb_font_e}, ${cb_size_e}, ${cb_lh}, ${cb_bg_e}, ${cb_rad_e}, ${cb_px_e}, ${cb_py_e}, ${cb_before_e}, ${cb_after_e}},
    BlockquoteSpec{${q_font_e}, ${q_color_e}, ${q_bar_e}, ${q_barColor_e}, ${q_padLeft_e}, ${q_before_e}, ${q_after_e}},
    RuleSpec{${r_h_e}, ${r_color_e}, ${r_before_e}, ${r_after_e}},
    ImageSpec{${im_rad_e}, ${im_mh_e}, ${im_before_e}, ${im_after_e}, ${im_ph_e}, ${im_phH_e}},
    TableSpec{${tb_size_e}, ${tb_lh}, ${tb_before_e}, ${tb_after_e}, ${tb_px_e}, ${tb_py_e}, ${tb_border_e}, ${tb_bColor_e}, ${tb_hWeight}, ${tb_hColor_e}, ${tb_hBg_e}},
    MarkSpec{${m_bg_e}, ${m_rad_e}, ${m_px_e}},
    FileCardSpec{${fc_size_e}, ${fc_bg_e}, ${fc_color_e}, ${fc_rad_e}, ${fc_px_e}, ${fc_py_e}, ${fc_gap_e}, ${fc_before_e}, ${fc_after_e}},
    DueSpec{${d_size_e}, ${d_lh}, ${d_px_e}, ${d_ml_e}, ${d_rad_e}, ${due_normal_e}, ${due_today_e}, ${due_over_e}, ${due_repeat_e}, ${due_done_e}},
    PropertiesSpec{${pr_before_e}, ${pr_after_e}, ${pr_size_e}, ${pr_bg_e}, ${pr_rad_e}, ${pr_px_e}, ${pr_py_e}, ${pr_rg_e}, ${pr_kmw_e}, ${pr_kc_e}, ${pr_kg_e}},
    NoticeSpec{${n_size_e}, ${n_color_e}},
    ${sel_color_e}
};")
    set(${out_var} "${block}" PARENT_SCOPE)
endfunction()

json_req(VERSION version)
emit_palette(LIGHT_PALETTE light)
emit_palette(DARK_PALETTE dark)
emit_font_stack(FONT_SANS sans)
emit_font_stack(FONT_SERIF serif)
emit_font_stack(FONT_MONO mono)
string(REPLACE "kFontsans" "kFontSans" FONT_SANS "${FONT_SANS}")
string(REPLACE "kFontserif" "kFontSerif" FONT_SERIF "${FONT_SERIF}")
string(REPLACE "kFontmono" "kFontMono" FONT_MONO "${FONT_MONO}")
emit_prose(PROSE_DEFAULT kProse "")
emit_prose(PROSE_READING kReading "reading")
emit_prose(PROSE_COMPACT kCompact "compact")

set(CONTENT "// Generated from spec/render/tokens.json by cmake/GenerateRenderTokens.cmake.
// Do not edit by hand; update spec/render/tokens.json and rebuild.
#pragma once

#include <QColor>
#include <array>
#include <cstdint>

namespace render_tokens {

inline constexpr int kVersion = ${VERSION};

struct Rgb {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    QColor color(float alpha = 1.0f) const {
        QColor c(r, g, b);
        if (alpha < 1.0f) c.setAlphaF(alpha);
        return c;
    }
};

struct Palette {
    Rgb canvas, surface, sunken, ink, ink2, muted, faint, line, hover;
    Rgb ivy, ivyHover, ivySoft, onIvy, ivyInk;
    Rgb warn, warnInk, warnSoft, danger, dangerSoft, ok, codeBg;
};

inline constexpr Palette kLight = {
${LIGHT_PALETTE}
};

inline constexpr Palette kDark = {
${DARK_PALETTE}
};

enum class ColorId {
    Transparent, Fixed,
    Canvas, Surface, Sunken, Ink, Ink2, Muted, Faint, Line, Hover,
    Ivy, IvyHover, IvySoft, OnIvy, IvyInk,
    Warn, WarnInk, WarnSoft, Danger, DangerSoft, Ok, CodeBg
};

struct ColorRef {
    ColorId id = ColorId::Transparent;
    float alpha = 1.0f;
    Rgb fixed{};

    QColor resolve(const Palette &p) const {
        switch (id) {
        case ColorId::Transparent: return QColor(0, 0, 0, 0);
        case ColorId::Fixed: return fixed.color(alpha);
        case ColorId::Canvas: return p.canvas.color(alpha);
        case ColorId::Surface: return p.surface.color(alpha);
        case ColorId::Sunken: return p.sunken.color(alpha);
        case ColorId::Ink: return p.ink.color(alpha);
        case ColorId::Ink2: return p.ink2.color(alpha);
        case ColorId::Muted: return p.muted.color(alpha);
        case ColorId::Faint: return p.faint.color(alpha);
        case ColorId::Line: return p.line.color(alpha);
        case ColorId::Hover: return p.hover.color(alpha);
        case ColorId::Ivy: return p.ivy.color(alpha);
        case ColorId::IvyHover: return p.ivyHover.color(alpha);
        case ColorId::IvySoft: return p.ivySoft.color(alpha);
        case ColorId::OnIvy: return p.onIvy.color(alpha);
        case ColorId::IvyInk: return p.ivyInk.color(alpha);
        case ColorId::Warn: return p.warn.color(alpha);
        case ColorId::WarnInk: return p.warnInk.color(alpha);
        case ColorId::WarnSoft: return p.warnSoft.color(alpha);
        case ColorId::Danger: return p.danger.color(alpha);
        case ColorId::DangerSoft: return p.dangerSoft.color(alpha);
        case ColorId::Ok: return p.ok.color(alpha);
        case ColorId::CodeBg: return p.codeBg.color(alpha);
        }
        return QColor(0, 0, 0, 0);
    }

    QColor resolve(bool dark) const { return resolve(dark ? kDark : kLight); }
};

enum class LengthUnit { Px, Em, Vh };

struct Length {
    double value = 0.0;
    LengthUnit unit = LengthUnit::Px;
    bool set = false;

    double px(double emBase, double viewportHeight = 0.0) const {
        if (!set) return 0.0;
        switch (unit) {
        case LengthUnit::Px: return value;
        case LengthUnit::Em: return value * emBase;
        case LengthUnit::Vh: return value * viewportHeight / 100.0;
        }
        return value;
    }
};

enum class FontRole { Inherit, Sans, Serif, Mono };

${FONT_SANS}
${FONT_SERIF}
${FONT_MONO}

struct BaseSpec {
    FontRole font;
    double size;
    double lineHeight;
    ColorRef color;
};

struct HeadingSpec {
    FontRole font;
    int weight;
    Length size;
    double lineHeight;
    Length before;
    Length after;
};

struct SpacingSpec {
    Length before;
    Length after;
};

struct ListSpec {
    Length before;
    Length after;
    Length indent;
    Length itemGap;
    Length nestedBefore;
    Length nestedAfter;
    ColorRef marker;
};

struct TaskSpec {
    Length box;
    Length boxTop;
    Length radius;
    Length border;
    ColorRef borderColor;
    ColorRef checked;
    ColorRef check;
    Length gap;
    ColorRef doneColor;
    bool doneStrike;
};

struct LinkSpec {
    ColorRef color;
    ColorRef underline;
    ColorRef hoverUnderline;
    Length thickness;
    Length offset;
};

struct WikiMissingSpec {
    ColorRef color;
    bool dashed;
};

struct StrongSpec {
    int weight;
};

struct InlineCodeSpec {
    FontRole font;
    Length size;
    ColorRef background;
    Length radius;
    Length padX;
    Length padY;
};

struct CodeBlockSpec {
    FontRole font;
    Length size;
    double lineHeight;
    ColorRef background;
    Length radius;
    Length padX;
    Length padY;
    Length before;
    Length after;
};

struct BlockquoteSpec {
    FontRole font;
    ColorRef color;
    Length bar;
    ColorRef barColor;
    Length padLeft;
    Length before;
    Length after;
};

struct RuleSpec {
    Length height;
    ColorRef color;
    Length before;
    Length after;
};

struct ImageSpec {
    Length radius;
    Length maxHeight;
    Length before;
    Length after;
    ColorRef placeholder;
    Length placeholderHeight;
};

struct TableSpec {
    Length size;
    double lineHeight;
    Length before;
    Length after;
    Length padX;
    Length padY;
    Length border;
    ColorRef borderColor;
    int headWeight;
    ColorRef headColor;
    ColorRef headBackground;
};

struct MarkSpec {
    ColorRef background;
    Length radius;
    Length padX;
};

struct FileCardSpec {
    Length size;
    ColorRef background;
    ColorRef color;
    Length radius;
    Length padX;
    Length padY;
    Length gap;
    Length before;
    Length after;
};

struct DueStyle {
    ColorRef color;
    ColorRef background;
};

struct DueSpec {
    Length size;
    double lineHeight;
    Length padX;
    Length marginLeft;
    Length radius;
    DueStyle normal;
    DueStyle today;
    DueStyle over;
    DueStyle repeat;
    DueStyle done;
};

struct PropertiesSpec {
    Length before;
    Length after;
    Length size;
    ColorRef background;
    Length radius;
    Length padX;
    Length padY;
    Length rowGap;
    Length keyMinWidth;
    ColorRef keyColor;
    Length keyGap;
};

struct NoticeSpec {
    Length size;
    ColorRef color;
};

struct ProseSpec {
    BaseSpec base;
    std::array<HeadingSpec, 6> heading;
    SpacingSpec paragraph;
    ListSpec list;
    TaskSpec task;
    LinkSpec link;
    WikiMissingSpec wikiMissing;
    StrongSpec strong;
    InlineCodeSpec inlineCode;
    CodeBlockSpec codeBlock;
    BlockquoteSpec blockquote;
    RuleSpec rule;
    ImageSpec image;
    TableSpec table;
    MarkSpec mark;
    FileCardSpec fileCard;
    DueSpec due;
    PropertiesSpec properties;
    NoticeSpec notice;
    ColorRef selection;
};

${PROSE_DEFAULT}

${PROSE_READING}

${PROSE_COMPACT}

enum class Variant { Prose, Reading, Compact };

inline constexpr const ProseSpec &specFor(Variant v) {
    switch (v) {
    case Variant::Prose: return kProse;
    case Variant::Reading: return kReading;
    case Variant::Compact: return kCompact;
    }
    return kProse;
}

} // namespace render_tokens
")

get_filename_component(OUT_DIR "${OUT_HEADER}" DIRECTORY)
file(MAKE_DIRECTORY "${OUT_DIR}")

# Only rewrite when content changes to avoid unnecessary rebuilds.
set(EXISTING "")
if(EXISTS "${OUT_HEADER}")
    file(READ "${OUT_HEADER}" EXISTING)
endif()
if(NOT EXISTING STREQUAL CONTENT)
    file(WRITE "${OUT_HEADER}" "${CONTENT}")
endif()
