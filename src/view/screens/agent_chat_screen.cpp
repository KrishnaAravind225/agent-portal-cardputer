/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "agent_chat_screen.h"

#include "agent_viewmodel.h"
#include "asset_manager.h"
#include "linux_input.h"
#include "theme.h"

#include <string>
#include <vector>

namespace screen {
namespace {

constexpr int kHeaderHeight = 22;
constexpr int kComposerHeight = 46;
constexpr int kStatusHeight = 20;

std::string textarea_text(lv_obj_t* ta) {
    const char* text = lv_textarea_get_text(ta);
    return text ? text : "";
}

std::string short_thread_label(const std::string& id) {
    // Strip the cardputer- prefix for a cleaner title.
    const std::string prefix = "cardputer-";
    if (id.rfind(prefix, 0) == 0) {
        return id.substr(prefix.size());
    }
    return id;
}

// --- To-do list parsing ------------------------------------------------------
//
// The server delivers the write_todos tool result as plain text, e.g.
//   Updated todo list to [{'content': 'Create a list', 'status': 'completed'},
//                         {'content': 'Check weather', 'status': 'in_progress'}]
// We parse it back into structured rows so the UI can render a real checklist.

struct TodoItem {
    std::string content;
    std::string status; // "completed", "in_progress", "pending"
};

// Returns true when the text looks like a todo-list tool result.
bool looks_like_todos(const std::string& text) {
    return text.find("todo list") != std::string::npos &&
           text.find("'content'") != std::string::npos;
}

// Finds the value of `key` (e.g. "'content'") within `obj`, which is a Python
// dict repr using single quotes. Returns the substring after `'key': `.
bool extract_field(const std::string& obj, const std::string& key, std::string& out) {
    const std::string needle = "'" + key + "':";
    auto pos = obj.find(needle);
    if (pos == std::string::npos) {
        return false;
    }
    pos += needle.size();
    // Skip spaces.
    while (pos < obj.size() && (obj[pos] == ' ' || obj[pos] == '\t')) {
        ++pos;
    }
    if (pos >= obj.size()) {
        return false;
    }
    const char quote = obj[pos];
    if (quote != '\'' && quote != '"') {
        // Bare token: read until comma or brace.
        const auto end = obj.find_first_of(",}]", pos);
        out = obj.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        return true;
    }
    ++pos;
    std::string value;
    while (pos < obj.size()) {
        char c = obj[pos++];
        if (c == '\\' && pos < obj.size()) {
            value.push_back(obj[pos++]);
            continue;
        }
        if (c == quote) {
            out = value;
            return true;
        }
        value.push_back(c);
    }
    out = value;
    return true;
}

// Parses `[{...}, {...}]` (Python dict list) into TodoItems.
std::vector<TodoItem> parse_todos(const std::string& text) {
    std::vector<TodoItem> items;
    std::size_t i = 0;
    while (i < text.size()) {
        const auto open = text.find('{', i);
        if (open == std::string::npos) {
            break;
        }
        const auto close = text.find('}', open);
        if (close == std::string::npos) {
            break;
        }
        const std::string obj = text.substr(open, close - open + 1);
        TodoItem item;
        const bool has_content = extract_field(obj, "content", item.content);
        extract_field(obj, "status", item.status);
        if (has_content && !item.content.empty()) {
            items.push_back(std::move(item));
        }
        i = close + 1;
    }
    return items;
}

std::string status_glyph(const std::string& status) {
    if (status == "completed") {
        return "[x]";
    }
    if (status == "in_progress") {
        return "[>]";
    }
    return "[ ]";
}

// Adds a clear, theme-independent focus ring so keyboard/TAB navigation is
// visible on every interactive control (custom styles otherwise hide the
// default LVGL focus outline).
void add_focus_outline(lv_obj_t* obj, const view::ThemePalette& colors) {
    lv_obj_set_style_outline_width(obj, 2, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_color(obj, colors.info, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_opa(obj, LV_OPA_COVER, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_pad(obj, 1, LV_STATE_FOCUSED);
}

} // namespace

AgentChatScreen::AgentChatScreen(viewmodel::AgentViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model.base_view_model(), assets), agent_(view_model), assets_(assets) {
    init();
}

void AgentChatScreen::build_content(lv_obj_t* root_obj) {
    // Keep app-level ESC/4 shortcuts off so characters reach the composer and
    // ESC can be handled by the widgets/group. Help and screenshot still work.
    platform::set_app_shortcuts_enabled(false);

    body_font_ = assets_.load_standard_font(11, app::StandardFontWeight::Regular);
    if (!body_font_) {
        body_font_ = &lv_font_montserrat_12;
    }

    lv_obj_set_style_bg_color(root_obj,
                              view::palette(agent_.base_view_model().is_dark_mode()).background, 0);
    lv_obj_set_style_bg_opa(root_obj, LV_OPA_COVER, 0);
    build_layout();
    apply_theme();
    rebuild_transcript();
    refresh_composer();
    update_voice_button();

    lv_subject_add_observer_obj(agent_.chat_revision_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* self = static_cast<AgentChatScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (self) {
                                        self->rebuild_transcript();
                                    }
                                },
                                root_obj,
                                this);
    lv_subject_add_observer_obj(agent_.attachment_count_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* self = static_cast<AgentChatScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (self) {
                                        self->refresh_composer();
                                    }
                                },
                                root_obj,
                                this);
    lv_subject_add_observer_obj(agent_.status_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* self = static_cast<AgentChatScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (self && self->conn_label_) {
                                        lv_label_set_text(self->conn_label_,
                                                          self->agent_.status().c_str());
                                    }
                                },
                                root_obj,
                                this);
    lv_subject_add_observer_obj(agent_.error_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* self = static_cast<AgentChatScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (self && self->error_label_) {
                                        lv_label_set_text(self->error_label_,
                                                          self->agent_.last_error().c_str());
                                    }
                                },
                                root_obj,
                                this);
    lv_subject_add_observer_obj(agent_.base_view_model().dark_mode_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* self = static_cast<AgentChatScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (self) {
                                        self->apply_theme();
                                    }
                                },
                                root_obj,
                                this);
    lv_subject_add_observer_obj(agent_.recording_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* self = static_cast<AgentChatScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (self) {
                                        self->update_voice_button();
                                    }
                                },
                                root_obj,
                                this);
    lv_subject_add_observer_obj(agent_.pending_audio_subject(),
                                [](lv_observer_t* observer, lv_subject_t*) {
                                    auto* self = static_cast<AgentChatScreen*>(
                                        lv_observer_get_user_data(observer));
                                    if (self) {
                                        self->update_voice_button();
                                    }
                                },
                                root_obj,
                                this);

    platform::reset_key_group();
    if (lv_group_t* group = platform::ensure_key_group()) {
        // Logical TAB order across the interaction controls. The transcript is
        // intentionally excluded so TAB only lands on visible, actionable
        // widgets (its Up/Down scrolling still works when it is focused by tap).
        lv_group_add_obj(group, input_);
        lv_group_add_obj(group, send_btn_);
        lv_group_add_obj(group, photo_btn_);
        lv_group_add_obj(group, voice_btn_);
        lv_group_add_obj(group, scroll_up_btn_);
        lv_group_add_obj(group, scroll_down_btn_);
        lv_group_add_obj(group, back_btn_);
        lv_group_focus_obj(input_);
    }
}

void AgentChatScreen::build_layout() {
    lv_obj_t* parent = root();

    header_ = lv_obj_create(parent);
    lv_obj_remove_style_all(header_);
    lv_obj_set_size(header_, LV_PCT(100), kHeaderHeight);
    lv_obj_align(header_, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_pad_hor(header_, 6, 0);
    lv_obj_clear_flag(header_, LV_OBJ_FLAG_SCROLLABLE);

    back_btn_ = lv_button_create(header_);
    lv_obj_set_size(back_btn_, 40, 18);
    lv_obj_align(back_btn_, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_radius(back_btn_, 4, 0);
    lv_obj_add_event_cb(back_btn_, back_cb, LV_EVENT_CLICKED, this);
    if (auto* back_label = lv_label_create(back_btn_)) {
        lv_label_set_text(back_label, "<");
        lv_obj_set_style_text_font(back_label, body_font_, 0);
        lv_obj_center(back_label);
    }

    conn_label_ = lv_label_create(header_);
    lv_label_set_text(conn_label_, "offline");
    lv_obj_set_style_text_font(conn_label_, body_font_, 0);
    lv_obj_set_width(conn_label_, 90);
    lv_label_set_long_mode(conn_label_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(conn_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(conn_label_, LV_ALIGN_RIGHT_MID, 0, 0);

    title_label_ = lv_label_create(header_);
    lv_label_set_text(title_label_, short_thread_label(agent_.active_thread()).c_str());
    lv_obj_set_style_text_font(title_label_, body_font_, 0);
    lv_label_set_long_mode(title_label_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(title_label_, 120);
    lv_obj_align(title_label_, LV_ALIGN_LEFT_MID, 84, 0);

    transcript_ = lv_obj_create(parent);
    lv_obj_remove_style_all(transcript_);
    lv_obj_set_size(transcript_, LV_PCT(100), 170 - kHeaderHeight - kComposerHeight);
    lv_obj_align(transcript_, LV_ALIGN_TOP_MID, 0, kHeaderHeight);
    lv_obj_set_flex_flow(transcript_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(transcript_, 3, 0);
    lv_obj_set_style_pad_hor(transcript_, 6, 0);
    lv_obj_set_style_pad_ver(transcript_, 2, 0);
    lv_obj_set_style_pad_bottom(transcript_, 14, 0);
    lv_obj_set_scroll_dir(transcript_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(transcript_, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(transcript_, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(transcript_, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(transcript_, view::palette(agent_.base_view_model().is_dark_mode()).text_disabled,
                              LV_PART_SCROLLBAR);
    lv_obj_add_flag(transcript_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(transcript_, LV_OBJ_FLAG_CLICKABLE);
    // Arrow / page keys scroll the transcript when it has focus.
    lv_obj_add_event_cb(transcript_, [](lv_event_t* event) {
        auto* self = static_cast<AgentChatScreen*>(lv_event_get_user_data(event));
        if (!self) {
            return;
        }
        const uint32_t key = lv_event_get_key(event);
        if (key == LV_KEY_UP) {
            self->scroll_transcript(-1);
        }
        else if (key == LV_KEY_DOWN) {
            self->scroll_transcript(1);
        }
        else if (key == LV_KEY_PREV) {
            self->scroll_transcript(-3);
        }
        else if (key == LV_KEY_NEXT) {
            self->scroll_transcript(3);
        }
    }, LV_EVENT_KEY, this);
    // The transcript is not part of the TAB group, so listen on the screen root
    // as well: arrow keys scroll the history. TAB (LV_KEY_NEXT/PREV) is left to
    // the group's focus navigation, and we stay out of the way while the
    // composer is focused so the caret keeps its normal cursor movement.
    lv_obj_add_event_cb(root(), [](lv_event_t* event) {
        auto* self = static_cast<AgentChatScreen*>(lv_event_get_user_data(event));
        if (!self || !self->input_) {
            return;
        }
        if (lv_group_get_focused(lv_group_get_default()) == self->input_) {
            return;
        }
        const uint32_t key = lv_event_get_key(event);
        if (key == LV_KEY_UP) {
            self->scroll_transcript(-1);
        }
        else if (key == LV_KEY_DOWN) {
            self->scroll_transcript(1);
        }
    }, LV_EVENT_KEY, this);

    // Scroll affordances in the header, placed left of the title (status owns
    // the right edge) so they never overlap the connection label.
    scroll_up_btn_ = lv_button_create(header_);
    lv_obj_set_size(scroll_up_btn_, 18, kHeaderHeight - 2);
    lv_obj_align(scroll_up_btn_, LV_ALIGN_LEFT_MID, 42, 0);
    lv_obj_set_style_radius(scroll_up_btn_, 4, 0);
    lv_obj_set_style_pad_all(scroll_up_btn_, 0, 0);
    lv_obj_add_event_cb(scroll_up_btn_, scroll_up_cb, LV_EVENT_CLICKED, this);
    if (auto* label = lv_label_create(scroll_up_btn_)) {
        lv_label_set_text(label, "^");
        lv_obj_set_style_text_font(label, body_font_, 0);
        lv_obj_center(label);
    }

    scroll_down_btn_ = lv_button_create(header_);
    lv_obj_set_size(scroll_down_btn_, 18, kHeaderHeight - 2);
    lv_obj_align(scroll_down_btn_, LV_ALIGN_LEFT_MID, 62, 0);
    lv_obj_set_style_radius(scroll_down_btn_, 4, 0);
    lv_obj_set_style_pad_all(scroll_down_btn_, 0, 0);
    lv_obj_add_event_cb(scroll_down_btn_, scroll_down_cb, LV_EVENT_CLICKED, this);
    if (auto* label = lv_label_create(scroll_down_btn_)) {
        lv_label_set_text(label, "v");
        lv_obj_set_style_text_font(label, body_font_, 0);
        lv_obj_center(label);
    }

    composer_ = lv_obj_create(parent);
    lv_obj_remove_style_all(composer_);
    lv_obj_set_size(composer_, LV_PCT(100), kComposerHeight);
    lv_obj_align(composer_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_pad_hor(composer_, 4, 0);
    lv_obj_set_style_pad_ver(composer_, 4, 0);
    lv_obj_set_flex_flow(composer_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(composer_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(composer_, 4, 0);
    lv_obj_clear_flag(composer_, LV_OBJ_FLAG_SCROLLABLE);

    // Media buttons with short labels; TAB/arrow keys move focus between them
    // and the text field via the shared key group.
    photo_btn_ = lv_button_create(composer_);
    lv_obj_set_size(photo_btn_, 30, 26);
    lv_obj_set_style_radius(photo_btn_, 6, 0);
    lv_obj_add_event_cb(photo_btn_, photo_cb, LV_EVENT_CLICKED, this);
    if (auto* label = lv_label_create(photo_btn_)) {
        lv_label_set_text(label, "PIC");
        lv_obj_set_style_text_font(label, body_font_, 0);
        lv_obj_center(label);
    }

    voice_btn_ = lv_button_create(composer_);
    lv_obj_set_size(voice_btn_, 34, 26);
    lv_obj_set_style_radius(voice_btn_, 6, 0);
    lv_obj_add_event_cb(voice_btn_, voice_cb, LV_EVENT_CLICKED, this);
    voice_label_ = lv_label_create(voice_btn_);
    lv_label_set_text(voice_label_, "MIC");
    lv_obj_set_style_text_font(voice_label_, body_font_, 0);
    lv_obj_center(voice_label_);

    input_ = lv_textarea_create(composer_);
    lv_obj_set_size(input_, 180, 30);
    lv_textarea_set_one_line(input_, true);
    lv_textarea_set_placeholder_text(input_, "Message...");
    lv_textarea_set_max_length(input_, 240);
    lv_textarea_set_cursor_click_pos(input_, false);
    lv_obj_set_style_text_font(input_, body_font_, 0);
    lv_obj_set_style_pad_all(input_, 3, 0);
    lv_obj_add_event_cb(input_, send_cb, LV_EVENT_READY, this);

    send_btn_ = lv_button_create(composer_);
    lv_obj_set_size(send_btn_, 40, 30);
    lv_obj_set_style_radius(send_btn_, 6, 0);
    lv_obj_add_event_cb(send_btn_, send_cb, LV_EVENT_CLICKED, this);
    if (auto* label = lv_label_create(send_btn_)) {
        lv_label_set_text(label, "Send");
        lv_obj_set_style_text_font(label, body_font_, 0);
        lv_obj_center(label);
    }

    // Error line sits just above the composer.
    error_label_ = lv_label_create(parent);
    lv_obj_set_width(error_label_, LV_PCT(100));
    lv_label_set_long_mode(error_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_font(error_label_, body_font_, 0);
    lv_obj_set_style_text_align(error_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(error_label_, LV_ALIGN_BOTTOM_MID, 0, -kComposerHeight);

    // Make keyboard/TAB focus obvious on every interactive control.
    const view::ThemePalette focus_colors = view::palette(agent_.base_view_model().is_dark_mode());
    add_focus_outline(back_btn_, focus_colors);
    add_focus_outline(scroll_up_btn_, focus_colors);
    add_focus_outline(scroll_down_btn_, focus_colors);
    add_focus_outline(photo_btn_, focus_colors);
    add_focus_outline(voice_btn_, focus_colors);
    add_focus_outline(input_, focus_colors);
    add_focus_outline(send_btn_, focus_colors);
}

void AgentChatScreen::rebuild_transcript() {
    if (!transcript_) {
        return;
    }
    lv_obj_clean(transcript_);
    if (title_label_) {
        lv_label_set_text(title_label_, short_thread_label(agent_.active_thread()).c_str());
    }

    const auto lines = agent_.chat_lines();
    const auto colors = view::palette(agent_.base_view_model().is_dark_mode());
    if (lines.empty()) {
        auto* hint = lv_label_create(transcript_);
        lv_label_set_text(hint, agent_.status().c_str());
        lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(hint, LV_PCT(100));
        lv_obj_set_style_text_font(hint, body_font_, 0);
        lv_obj_set_style_text_color(hint, colors.text_disabled, 0);
        lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }

    for (const auto& line : lines) {
        const bool human = line.role == "human";
        const bool tool = line.role == "tool";

        // To-do tool results render as a dedicated checklist card.
        if (tool && looks_like_todos(line.text)) {
            const auto todos = parse_todos(line.text);

            auto* card = lv_obj_create(transcript_);
            lv_obj_remove_style_all(card);
            lv_obj_set_width(card, LV_PCT(100));
            lv_obj_set_height(card, LV_SIZE_CONTENT);
            lv_obj_set_style_pad_all(card, 6, 0);
            lv_obj_set_style_radius(card, 6, 0);
            lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(card, colors.surface, 0);
            lv_obj_set_style_border_width(card, 1, 0);
            lv_obj_set_style_border_color(card, colors.border, 0);
            lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_style_pad_row(card, 3, 0);
            lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

            auto* header = lv_label_create(card);
            lv_label_set_text(header, "To-do list");
            lv_obj_set_style_text_font(header, body_font_, 0);
            lv_obj_set_style_text_color(header, colors.primary, 0);

            for (const auto& todo : todos) {
                auto* row = lv_obj_create(card);
                lv_obj_remove_style_all(row);
                lv_obj_set_width(row, LV_PCT(100));
                lv_obj_set_height(row, LV_SIZE_CONTENT);
                lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
                lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                                      LV_FLEX_ALIGN_START);
                lv_obj_set_style_pad_column(row, 4, 0);
                lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

                auto* glyph = lv_label_create(row);
                lv_label_set_text(glyph, status_glyph(todo.status).c_str());
                lv_obj_set_style_text_font(glyph, body_font_, 0);
                lv_color_t glyph_color = colors.text_disabled;
                if (todo.status == "completed") {
                    glyph_color = colors.success;
                }
                else if (todo.status == "in_progress") {
                    glyph_color = colors.info;
                }
                lv_obj_set_style_text_color(glyph, glyph_color, 0);

                auto* item = lv_label_create(row);
                lv_label_set_text(item, todo.content.c_str());
                lv_label_set_long_mode(item, LV_LABEL_LONG_WRAP);
                lv_obj_set_flex_grow(item, 1);
                lv_obj_set_style_text_font(item, body_font_, 0);
                // Strike-through-ish: completed items are dimmed.
                lv_obj_set_style_text_color(item,
                                            todo.status == "completed" ? colors.text_disabled
                                                                       : colors.text,
                                            0);
            }

            if (todos.empty()) {
                auto* raw = lv_label_create(card);
                lv_label_set_text(raw, line.text.c_str());
                lv_label_set_long_mode(raw, LV_LABEL_LONG_WRAP);
                lv_obj_set_style_text_font(raw, body_font_, 0);
                lv_obj_set_style_text_color(raw, colors.text, 0);
            }
            continue;
        }

        auto* bubble = lv_obj_create(transcript_);
        lv_obj_remove_style_all(bubble);
        lv_obj_set_width(bubble, LV_PCT(tool ? 100 : 92));
        lv_obj_set_height(bubble, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(bubble, 4, 0);
        lv_obj_set_style_radius(bubble, 6, 0);
        lv_obj_set_style_bg_opa(bubble, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(bubble,
                                  tool ? colors.surface : (human ? colors.primary : colors.button), 0);
        lv_obj_clear_flag(bubble, LV_OBJ_FLAG_SCROLLABLE);
        if (human) {
            lv_obj_set_style_translate_x(bubble, 8, 0);
        }

        auto* label = lv_label_create(bubble);
        lv_label_set_text(label, line.text.empty() ? "(attachment)" : line.text.c_str());
        lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(label, LV_PCT(100));
        lv_obj_set_style_text_font(label, body_font_, 0);
        lv_obj_set_style_text_color(label, human ? colors.background : colors.text, 0);

        if (!line.image_data_url.empty()) {
            auto* note = lv_label_create(bubble);
            lv_label_set_text(note, "[image]");
            lv_obj_set_style_text_font(note, body_font_, 0);
            lv_obj_set_style_text_color(note, colors.info, 0);
        }
    }

    // Keep the newest message in view.
    lv_obj_update_layout(transcript_);
    lv_obj_scroll_to_y(transcript_, LV_COORD_MAX, LV_ANIM_OFF);
}

void AgentChatScreen::refresh_composer() {
    if (input_) {
        const auto& attachments = agent_.attachments();
        if (attachments.empty()) {
            lv_textarea_set_placeholder_text(input_, "Message...");
        }
        else {
            const std::string text =
                std::to_string(attachments.size()) + " attached - add a note or Send";
            lv_textarea_set_placeholder_text(input_, text.c_str());
        }
    }
    if (error_label_) {
        lv_label_set_text(error_label_, agent_.last_error().c_str());
    }
}

void AgentChatScreen::apply_theme() {
    const auto colors = view::palette(agent_.base_view_model().is_dark_mode());
    if (header_) {
        lv_obj_set_style_bg_color(header_, colors.bar, 0);
        lv_obj_set_style_bg_opa(header_, LV_OPA_COVER, 0);
    }
    if (title_label_) {
        lv_obj_set_style_text_color(title_label_, colors.text, 0);
    }
    if (conn_label_) {
        lv_label_set_text(conn_label_, agent_.status().c_str());
        lv_obj_set_style_text_color(conn_label_, colors.text_disabled, 0);
    }
    if (error_label_) {
        lv_obj_set_style_text_color(error_label_, colors.error, 0);
    }
    if (composer_) {
        lv_obj_set_style_bg_color(composer_, colors.bar, 0);
        lv_obj_set_style_bg_opa(composer_, LV_OPA_COVER, 0);
    }
    if (input_) {
        lv_obj_set_style_bg_color(input_, colors.button, 0);
        lv_obj_set_style_text_color(input_, colors.text, 0);
        lv_obj_set_style_border_color(input_, colors.border, 0);
        lv_obj_set_style_border_width(input_, 1, 0);
    }
    if (send_btn_) {
        lv_obj_set_style_bg_color(send_btn_, colors.primary, 0);
        lv_obj_set_style_bg_opa(send_btn_, LV_OPA_COVER, 0);
        if (auto* label = lv_obj_get_child(send_btn_, 0)) {
            lv_obj_set_style_text_color(label, colors.background, 0);
        }
    }
    for (auto* btn : {photo_btn_, voice_btn_}) {
        if (!btn) {
            continue;
        }
        lv_obj_set_style_bg_color(btn, colors.surface, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        if (auto* label = lv_obj_get_child(btn, 0)) {
            lv_obj_set_style_text_color(label, colors.text, 0);
        }
    }
    if (back_btn_) {
        lv_obj_set_style_bg_color(back_btn_, colors.button, 0);
        lv_obj_set_style_bg_opa(back_btn_, LV_OPA_COVER, 0);
        if (auto* label = lv_obj_get_child(back_btn_, 0)) {
            lv_obj_set_style_text_color(label, colors.text, 0);
        }
    }
    for (auto* btn : {scroll_up_btn_, scroll_down_btn_}) {
        if (!btn) {
            continue;
        }
        lv_obj_set_style_bg_color(btn, colors.button, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        if (auto* label = lv_obj_get_child(btn, 0)) {
            lv_obj_set_style_text_color(label, colors.text, 0);
        }
    }
    if (transcript_) {
        lv_obj_set_style_bg_color(transcript_, colors.text_disabled, LV_PART_SCROLLBAR);
    }
    // Keep the focus ring in sync with the active palette.
    for (auto* obj : {back_btn_, scroll_up_btn_, scroll_down_btn_, photo_btn_, voice_btn_,
                      static_cast<lv_obj_t*>(input_), send_btn_}) {
        if (obj) {
            add_focus_outline(obj, colors);
        }
    }
    rebuild_transcript();
}

void AgentChatScreen::send_cb(lv_event_t* event) {
    auto* self = static_cast<AgentChatScreen*>(lv_event_get_user_data(event));
    if (!self || !self->input_) {
        return;
    }
    const std::string text = textarea_text(self->input_);
    const bool has_attachment = !self->agent_.attachments().empty();
    if (text.empty() && !has_attachment) {
        return;
    }
    self->agent_.set_draft(text);
    self->agent_.send_text(text);
    lv_textarea_set_text(self->input_, "");
}

void AgentChatScreen::back_cb(lv_event_t* event) {
    auto* self = static_cast<AgentChatScreen*>(lv_event_get_user_data(event));
    if (self) {
        self->agent_.return_to_threads();
    }
}

void AgentChatScreen::photo_cb(lv_event_t* event) {
    auto* self = static_cast<AgentChatScreen*>(lv_event_get_user_data(event));
    if (self) {
        self->agent_.capture_photo();
    }
}

void AgentChatScreen::voice_cb(lv_event_t* event) {
    auto* self = static_cast<AgentChatScreen*>(lv_event_get_user_data(event));
    if (!self) {
        return;
    }
    // State machine: idle -> record; recording -> stop; has clip -> play.
    if (self->agent_.recording_in_progress()) {
        self->agent_.stop_voice_recording();
    }
    else if (self->agent_.has_pending_recording()) {
        self->agent_.play_voice_recording();
    }
    else {
        self->agent_.start_voice_recording();
    }
}

void AgentChatScreen::update_voice_button() {
    if (!voice_label_) {
        return;
    }
    const auto colors = view::palette(agent_.base_view_model().is_dark_mode());
    if (agent_.recording_in_progress()) {
        lv_label_set_text(voice_label_, "STOP");
        if (voice_btn_) {
            lv_obj_set_style_bg_color(voice_btn_, colors.error, 0);
            lv_obj_set_style_bg_opa(voice_btn_, LV_OPA_COVER, 0);
        }
    }
    else if (agent_.has_pending_recording()) {
        lv_label_set_text(voice_label_, "PLAY");
        if (voice_btn_) {
            lv_obj_set_style_bg_color(voice_btn_, colors.success, 0);
            lv_obj_set_style_bg_opa(voice_btn_, LV_OPA_COVER, 0);
        }
    }
    else {
        lv_label_set_text(voice_label_, "MIC");
        if (voice_btn_) {
            lv_obj_set_style_bg_color(voice_btn_, colors.surface, 0);
            lv_obj_set_style_bg_opa(voice_btn_, LV_OPA_COVER, 0);
        }
    }
}

void AgentChatScreen::scroll_transcript(int direction) {
    if (!transcript_) {
        return;
    }
    // direction: -1 = up (older), +1 = down (newer). LVGL's scroll_by uses the
    // opposite sign for "down", so negate here once for all callers.
    lv_obj_scroll_by_bounded(transcript_, 0, -direction * 40, LV_ANIM_ON);
}

void AgentChatScreen::scroll_up_cb(lv_event_t* event) {
    auto* self = static_cast<AgentChatScreen*>(lv_event_get_user_data(event));
    if (self) {
        self->scroll_transcript(-1);
    }
}

void AgentChatScreen::scroll_down_cb(lv_event_t* event) {
    auto* self = static_cast<AgentChatScreen*>(lv_event_get_user_data(event));
    if (self) {
        self->scroll_transcript(1);
    }
}

} // namespace screen
