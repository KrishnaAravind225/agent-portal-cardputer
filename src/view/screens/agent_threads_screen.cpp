/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "agent_threads_screen.h"

#include "agent_viewmodel.h"
#include "asset_manager.h"
#include "bindings.h"
#include "linux_input.h"
#include "theme.h"

#include <string>

namespace screen {
namespace {

// Each list row carries a heap-allocated thread id in its user data, freed on
// the row's LV_EVENT_DELETE.
std::string row_thread_id(lv_obj_t* row) {
    auto* value = static_cast<std::string*>(lv_obj_get_user_data(row));
    return value ? *value : std::string();
}

} // namespace

AgentThreadsScreen::AgentThreadsScreen(viewmodel::AgentViewModel& view_model,
                                       app::AssetManager& assets)
    : BaseScreen(view_model.base_view_model(), assets), agent_(view_model), assets_(assets) {
    init();
}

void AgentThreadsScreen::build_content(lv_obj_t* root_obj) {
    platform::set_app_shortcuts_enabled(false);

    lv_obj_set_style_bg_color(root_obj,
                              view::palette(agent_.base_view_model().is_dark_mode()).background, 0);
    lv_obj_set_style_bg_opa(root_obj, LV_OPA_COVER, 0);
    build_layout();
    apply_theme();

    // Reset the focus group before repopulating it from this screen's widgets.
    platform::reset_key_group();
    if (lv_group_t* group = platform::ensure_key_group()) {
        lv_group_add_obj(group, refresh_btn_);
        lv_group_add_obj(group, new_btn_);
        lv_group_add_obj(group, quit_btn_);
    }
    rebuild_list();
    if (lv_group_t* group = platform::ensure_key_group()) {
        lv_group_focus_obj(new_btn_);
    }

    lv_subject_add_observer_obj(agent_.thread_count_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* self = static_cast<AgentThreadsScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (self) {
                                        self->rebuild_list();
                                    }
                                },
                                root_obj,
                                this);
    lv_subject_add_observer_obj(agent_.base_view_model().dark_mode_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* self = static_cast<AgentThreadsScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (self) {
                                        self->apply_theme();
                                    }
                                },
                                root_obj,
                                this);
}

void AgentThreadsScreen::build_layout() {
    lv_obj_t* parent = root();

    const lv_font_t* title_font = assets_.load_standard_font(14);
    const lv_font_t* small_font = assets_.load_standard_font(10, app::StandardFontWeight::Regular);
    if (!small_font) {
        small_font = &lv_font_montserrat_10;
    }

    header_ = lv_obj_create(parent);
    lv_obj_remove_style_all(header_);
    lv_obj_set_size(header_, LV_PCT(100), 26);
    lv_obj_align(header_, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_pad_hor(header_, 8, 0);
    lv_obj_clear_flag(header_, LV_OBJ_FLAG_SCROLLABLE);

    header_title_ = lv_label_create(header_);
    lv_label_set_text(header_title_, "Conversations");
    lv_obj_set_style_text_font(header_title_, title_font ? title_font : &lv_font_montserrat_14, 0);
    lv_obj_align(header_title_, LV_ALIGN_LEFT_MID, 0, 0);

    status_label_ = lv_label_create(header_);
    lv_label_set_text(status_label_, agent_.status().c_str());
    lv_obj_set_style_text_font(status_label_, small_font, 0);
    lv_obj_align(status_label_, LV_ALIGN_LEFT_MID, 0, 0);

    refresh_btn_ = lv_button_create(header_);
    lv_obj_set_size(refresh_btn_, 52, 20);
    lv_obj_align(refresh_btn_, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_radius(refresh_btn_, 5, 0);
    lv_obj_add_event_cb(refresh_btn_, [](lv_event_t* event) {
        auto* self = static_cast<AgentThreadsScreen*>(lv_event_get_user_data(event));
        if (self) {
            self->agent_.refresh_threads();
        }
    }, LV_EVENT_CLICKED, this);
    auto* refresh_label = lv_label_create(refresh_btn_);
    lv_label_set_text(refresh_label, "Sync");
    lv_obj_set_style_text_font(refresh_label, small_font, 0);
    lv_obj_center(refresh_label);

    list_ = lv_obj_create(parent);
    lv_obj_remove_style_all(list_);
    lv_obj_set_size(list_, LV_PCT(100), 170 - 26 - 34);
    lv_obj_align(list_, LV_ALIGN_TOP_MID, 0, 26);
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list_, 3, 0);
    lv_obj_set_style_pad_hor(list_, 6, 0);
    lv_obj_set_style_pad_ver(list_, 3, 0);
    lv_obj_set_scroll_dir(list_, LV_DIR_VER);

    footer_ = lv_obj_create(parent);
    lv_obj_remove_style_all(footer_);
    lv_obj_set_size(footer_, LV_PCT(100), 34);
    lv_obj_align(footer_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_pad_hor(footer_, 8, 0);
    lv_obj_set_flex_flow(footer_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(footer_, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(footer_, 6, 0);
    lv_obj_clear_flag(footer_, LV_OBJ_FLAG_SCROLLABLE);

    auto* new_btn = lv_button_create(footer_);
    lv_obj_set_size(new_btn, 220, 26);
    lv_obj_set_style_radius(new_btn, 6, 0);
    lv_obj_add_event_cb(new_btn, new_thread_cb, LV_EVENT_CLICKED, this);
    auto* new_label = lv_label_create(new_btn);
    lv_label_set_text(new_label, "+ New conversation");
    lv_obj_set_style_text_font(new_label, small_font, 0);
    lv_obj_center(new_label);
    new_btn_ = new_btn;

    quit_btn_ = lv_button_create(footer_);
    lv_obj_set_size(quit_btn_, 64, 26);
    lv_obj_set_style_radius(quit_btn_, 6, 0);
    lv_obj_add_event_cb(quit_btn_, [](lv_event_t* event) {
        auto* self = static_cast<AgentThreadsScreen*>(lv_event_get_user_data(event));
        if (self) {
            self->agent_.base_view_model().request_quit();
        }
    }, LV_EVENT_CLICKED, this);
    auto* quit_label = lv_label_create(quit_btn_);
    lv_label_set_text(quit_label, "Quit");
    lv_obj_set_style_text_font(quit_label, small_font, 0);
    lv_obj_center(quit_label);
}

void AgentThreadsScreen::rebuild_list() {
    if (!list_) {
        return;
    }
    lv_obj_clean(list_);
    if (status_label_) {
        lv_label_set_text(status_label_, agent_.status().c_str());
    }

    const auto& threads = agent_.threads();
    const lv_font_t* small_font = assets_.load_standard_font(11, app::StandardFontWeight::Regular);
    if (!small_font) {
        small_font = &lv_font_montserrat_12;
    }
    const auto colors = view::palette(agent_.base_view_model().is_dark_mode());

    if (threads.empty()) {
        auto* empty = lv_label_create(list_);
        lv_label_set_text(empty, agent_.last_error().empty()
                                     ? "No cardputer conversations yet.\nTap New to start one."
                                     : agent_.last_error().c_str());
        lv_label_set_long_mode(empty, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(empty, 300);
        lv_obj_set_style_text_font(empty, small_font, 0);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(empty, colors.text_disabled, 0);
        lv_obj_set_style_pad_top(empty, 16, 0);
        return;
    }

    for (const auto& id : threads) {
        auto* row = lv_button_create(list_);
        lv_obj_set_size(row, LV_PCT(100), 26);
        lv_obj_set_style_radius(row, 5, 0);
        lv_obj_add_event_cb(row, thread_click_cb, LV_EVENT_CLICKED, this);
        lv_obj_set_user_data(row, new std::string(id));
        lv_obj_add_event_cb(row, [](lv_event_t* event) {
            delete static_cast<std::string*>(lv_obj_get_user_data(
                static_cast<lv_obj_t*>(lv_event_get_target(event))));
        }, LV_EVENT_DELETE, nullptr);

        auto* label = lv_label_create(row);
        lv_label_set_text(label, id.c_str());
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, LV_PCT(96));
        lv_obj_set_style_text_font(label, small_font, 0);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 6, 0);
        lv_obj_set_style_text_color(label, colors.text, 0);

        if (lv_group_t* group = platform::ensure_key_group()) {
            lv_group_add_obj(group, row);
        }
    }
}

void AgentThreadsScreen::apply_theme() {
    const auto colors = view::palette(agent_.base_view_model().is_dark_mode());
    if (header_) {
        lv_obj_set_style_bg_color(header_, colors.bar, 0);
        lv_obj_set_style_bg_opa(header_, LV_OPA_COVER, 0);
    }
    if (header_title_) {
        lv_obj_set_style_text_color(header_title_, colors.text, 0);
    }
    if (status_label_) {
        lv_obj_set_style_text_color(status_label_, colors.text_disabled, 0);
    }
    if (refresh_btn_) {
        lv_obj_set_style_bg_color(refresh_btn_, colors.button, 0);
        lv_obj_set_style_bg_opa(refresh_btn_, LV_OPA_COVER, 0);
        if (auto* label = lv_obj_get_child(refresh_btn_, 0)) {
            lv_obj_set_style_text_color(label, colors.primary, 0);
        }
    }
    if (new_btn_) {
        lv_obj_set_style_bg_color(new_btn_, colors.primary, 0);
        lv_obj_set_style_bg_opa(new_btn_, LV_OPA_COVER, 0);
        if (auto* label = lv_obj_get_child(new_btn_, 0)) {
            lv_obj_set_style_text_color(label, colors.background, 0);
        }
    }
    if (footer_) {
        lv_obj_set_style_bg_color(footer_, colors.bar, 0);
        lv_obj_set_style_bg_opa(footer_, LV_OPA_COVER, 0);
    }
    if (quit_btn_) {
        lv_obj_set_style_bg_color(quit_btn_, colors.error, 0);
        lv_obj_set_style_bg_opa(quit_btn_, LV_OPA_COVER, 0);
        if (auto* label = lv_obj_get_child(quit_btn_, 0)) {
            lv_obj_set_style_text_color(label, colors.background, 0);
        }
    }
    // Repaint rows with the current palette.
    rebuild_list();
}

void AgentThreadsScreen::new_thread_cb(lv_event_t* event) {
    auto* self = static_cast<AgentThreadsScreen*>(lv_event_get_user_data(event));
    if (!self) {
        return;
    }
    self->agent_.new_thread();
}

void AgentThreadsScreen::thread_click_cb(lv_event_t* event) {
    auto* self = static_cast<AgentThreadsScreen*>(lv_event_get_user_data(event));
    auto* row = static_cast<lv_obj_t*>(lv_event_get_current_target(event));
    if (!self || !row) {
        return;
    }
    const std::string id = row_thread_id(row);
    if (!id.empty()) {
        self->agent_.open_thread(id);
    }
}

} // namespace screen
