/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_screen.h"

namespace viewmodel {
class AgentViewModel;
}

namespace screen {

class AgentChatScreen : public BaseScreen {
public:
    AgentChatScreen(viewmodel::AgentViewModel& view_model, app::AssetManager& assets);

protected:
    void build_content(lv_obj_t* content) override;
    bool full_layout() const override { return true; }

private:
    static void send_cb(lv_event_t* event);
    static void back_cb(lv_event_t* event);
    static void photo_cb(lv_event_t* event);
    static void voice_cb(lv_event_t* event);
    static void scroll_up_cb(lv_event_t* event);
    static void scroll_down_cb(lv_event_t* event);

    void build_layout();
    void rebuild_transcript();
    void refresh_composer();
    void apply_theme();
    void scroll_transcript(int direction);
    void update_voice_button();

    viewmodel::AgentViewModel& agent_;
    app::AssetManager& assets_;

    lv_obj_t* header_{nullptr};
    lv_obj_t* title_label_{nullptr};
    lv_obj_t* conn_label_{nullptr};
    lv_obj_t* transcript_{nullptr};
    lv_obj_t* scroll_up_btn_{nullptr};
    lv_obj_t* scroll_down_btn_{nullptr};
    lv_obj_t* composer_{nullptr};
    lv_obj_t* input_{nullptr};
    lv_obj_t* send_btn_{nullptr};
    lv_obj_t* photo_btn_{nullptr};
    lv_obj_t* voice_btn_{nullptr};
    lv_obj_t* voice_label_{nullptr};
    lv_obj_t* back_btn_{nullptr};
    lv_obj_t* error_label_{nullptr};
    const lv_font_t* body_font_{nullptr};
};

} // namespace screen
