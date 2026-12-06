/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "agent_login_screen.h"

#include "agent_viewmodel.h"
#include "asset_manager.h"
#include "bindings.h"
#include "linux_input.h"
#include "theme.h"

#include <string>

namespace screen {
namespace {

constexpr int kScreenW = 320;
constexpr int kScreenH = 170;

std::string textarea_text(lv_obj_t* ta) {
    const char* text = lv_textarea_get_text(ta);
    return text ? text : "";
}

} // namespace

AgentLoginScreen::AgentLoginScreen(viewmodel::AgentViewModel& view_model,
                                   app::AssetManager& assets)
    : BaseScreen(view_model.base_view_model(), assets), agent_(view_model), assets_(assets) {
    init();
}

void AgentLoginScreen::build_content(lv_obj_t* root) {
    platform::set_app_shortcuts_enabled(false);

    lv_obj_set_style_bg_color(root, view::palette(agent_.base_view_model().is_dark_mode()).background, 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(root, 6, 0);

    panel_ = lv_obj_create(root);
    lv_obj_remove_style_all(panel_);
    lv_obj_set_size(panel_, kScreenW - 12, kScreenH - 12);
    lv_obj_center(panel_);
    lv_obj_set_flex_flow(panel_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(panel_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(panel_, 4, 0);
    lv_obj_clear_flag(panel_, LV_OBJ_FLAG_SCROLLABLE);

    title_label_ = lv_label_create(panel_);
    lv_label_set_text(title_label_, "Agent Portal");
    const lv_font_t* title_font = assets_.load_standard_font(16);
    lv_obj_set_style_text_font(title_label_, title_font ? title_font : &lv_font_montserrat_16, 0);

    build_form(panel_);

    hint_label_ = lv_label_create(panel_);
    lv_label_set_text(hint_label_, "TAB to focus fields  -  ENTER to submit");
    const lv_font_t* small = assets_.load_standard_font(10, app::StandardFontWeight::Regular);
    if (!small) {
        small = &lv_font_montserrat_10;
    }
    lv_obj_set_style_text_font(hint_label_, small, 0);
    lv_obj_set_style_text_align(hint_label_, LV_TEXT_ALIGN_CENTER, 0);

    apply_theme();
    refresh_status();
    refresh_error();

    lv_subject_add_observer_obj(agent_.status_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* screen_ptr = static_cast<AgentLoginScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (screen_ptr) {
                                        screen_ptr->refresh_status();
                                    }
                                },
                                panel_,
                                this);
    lv_subject_add_observer_obj(agent_.error_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* screen_ptr = static_cast<AgentLoginScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (screen_ptr) {
                                        screen_ptr->refresh_error();
                                    }
                                },
                                panel_,
                                this);
    lv_subject_add_observer_obj(agent_.base_view_model().dark_mode_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* screen_ptr = static_cast<AgentLoginScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (screen_ptr) {
                                        screen_ptr->apply_theme();
                                    }
                                },
                                panel_,
                                this);

    // Focus the username field so typing works immediately.
    platform::reset_key_group();
    if (lv_group_t* group = platform::ensure_key_group()) {
        lv_group_add_obj(group, user_ta_);
        lv_group_add_obj(group, pass_ta_);
        lv_group_add_obj(group, submit_btn_);
        lv_group_focus_obj(user_ta_);
    }

    // If both credentials came from config, sign in automatically.
    if (agent_.has_prefilled_credentials()) {
        submit();
    }
}

void AgentLoginScreen::build_form(lv_obj_t* parent) {
    const lv_font_t* field_font = assets_.load_standard_font(12, app::StandardFontWeight::Regular);
    if (!field_font) {
        field_font = &lv_font_montserrat_12;
    }

    const auto make_field = [&](const char* placeholder) {
        auto* ta = lv_textarea_create(parent);
        lv_obj_set_size(ta, 260, 26);
        lv_textarea_set_one_line(ta, true);
        lv_textarea_set_placeholder_text(ta, placeholder);
        lv_textarea_set_max_length(ta, 96);
        lv_textarea_set_cursor_click_pos(ta, false);
        lv_obj_set_style_text_font(ta, field_font, 0);
        lv_obj_set_style_pad_all(ta, 4, 0);
        return ta;
    };

    user_ta_ = make_field("username");
    pass_ta_ = make_field("password");
    lv_textarea_set_password_mode(pass_ta_, true);

    // Pre-fill from config so the common case is one tap.
    const std::string pre_user = agent_.prefilled_username();
    const std::string pre_pass = agent_.prefilled_password();
    if (!pre_user.empty()) {
        lv_textarea_set_text(user_ta_, pre_user.c_str());
    }
    if (!pre_pass.empty()) {
        lv_textarea_set_text(pass_ta_, pre_pass.c_str());
    }

    // ENTER on either field submits.
    lv_obj_add_event_cb(user_ta_, submit_cb, LV_EVENT_READY, this);
    lv_obj_add_event_cb(pass_ta_, submit_cb, LV_EVENT_READY, this);

    submit_btn_ = lv_button_create(parent);
    lv_obj_set_size(submit_btn_, 120, 28);
    lv_obj_set_style_radius(submit_btn_, 6, 0);
    lv_obj_add_event_cb(submit_btn_, submit_cb, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(submit_btn_, submit_cb, LV_EVENT_READY, this);

    submit_label_ = lv_label_create(submit_btn_);
    lv_label_set_text(submit_label_, "Sign in");
    lv_obj_set_style_text_font(submit_label_, field_font, 0);
    lv_obj_center(submit_label_);

    status_label_ = lv_label_create(parent);
    lv_obj_set_width(status_label_, 280);
    lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(status_label_, agent_.status().c_str());

    error_label_ = lv_label_create(parent);
    lv_obj_set_width(error_label_, 280);
    lv_label_set_long_mode(error_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(error_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(error_label_, "");
}

void AgentLoginScreen::submit() {
    const std::string user = textarea_text(user_ta_);
    const std::string pass = textarea_text(pass_ta_);
    agent_.login(user, pass);
}

void AgentLoginScreen::refresh_status() {
    if (status_label_) {
        lv_label_set_text(status_label_, agent_.status().c_str());
    }
    if (submit_label_) {
        lv_label_set_text(submit_label_, agent_.status() == "Signing in..." ? "Signing in" : "Sign in");
    }
}

void AgentLoginScreen::refresh_error() {
    if (!error_label_) {
        return;
    }
    lv_label_set_text(error_label_, agent_.last_error().c_str());
}

void AgentLoginScreen::apply_theme() {
    const auto colors = view::palette(agent_.base_view_model().is_dark_mode());
    if (panel_) {
        lv_obj_set_style_bg_color(panel_, colors.surface, 0);
        lv_obj_set_style_bg_opa(panel_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(panel_, 10, 0);
        lv_obj_set_style_border_width(panel_, 1, 0);
        lv_obj_set_style_border_color(panel_, colors.border, 0);
        lv_obj_set_style_pad_all(panel_, 10, 0);
    }
    if (title_label_) {
        lv_obj_set_style_text_color(title_label_, colors.text, 0);
    }
    if (submit_btn_) {
        lv_obj_set_style_bg_color(submit_btn_, colors.primary, 0);
        lv_obj_set_style_bg_opa(submit_btn_, LV_OPA_COVER, 0);
    }
    if (submit_label_) {
        lv_obj_set_style_text_color(submit_label_, colors.background, 0);
    }
    if (status_label_) {
        lv_obj_set_style_text_color(status_label_, colors.text_disabled, 0);
    }
    if (error_label_) {
        lv_obj_set_style_text_color(error_label_, colors.error, 0);
    }
    if (hint_label_) {
        lv_obj_set_style_text_color(hint_label_, colors.text_disabled, 0);
    }
    for (auto* ta : {user_ta_, pass_ta_}) {
        if (!ta) {
            continue;
        }
        lv_obj_set_style_bg_color(ta, colors.button, 0);
        lv_obj_set_style_text_color(ta, colors.text, 0);
        lv_obj_set_style_border_color(ta, colors.border, 0);
        lv_obj_set_style_border_width(ta, 1, 0);
    }
}

void AgentLoginScreen::submit_cb(lv_event_t* event) {
    auto* self = static_cast<AgentLoginScreen*>(lv_event_get_user_data(event));
    if (self) {
        self->submit();
    }
}

} // namespace screen
