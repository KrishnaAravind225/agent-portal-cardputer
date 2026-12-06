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

class AgentThreadsScreen : public BaseScreen {
public:
    AgentThreadsScreen(viewmodel::AgentViewModel& view_model, app::AssetManager& assets);

protected:
    void build_content(lv_obj_t* content) override;
    bool full_layout() const override { return true; }

private:
    static void new_thread_cb(lv_event_t* event);
    static void thread_click_cb(lv_event_t* event);

    void build_layout();
    void rebuild_list();
    void apply_theme();

    viewmodel::AgentViewModel& agent_;
    app::AssetManager& assets_;

    lv_obj_t* header_{nullptr};
    lv_obj_t* header_title_{nullptr};
    lv_obj_t* status_label_{nullptr};
    lv_obj_t* refresh_btn_{nullptr};
    lv_obj_t* list_{nullptr};
    lv_obj_t* footer_{nullptr};
    lv_obj_t* new_btn_{nullptr};
    lv_obj_t* quit_btn_{nullptr};
};

} // namespace screen
