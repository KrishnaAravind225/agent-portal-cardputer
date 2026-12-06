/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_screen.h"

#include <string>

namespace viewmodel {
class AgentViewModel;
}

namespace screen {

class AgentLoginScreen : public BaseScreen {
public:
    AgentLoginScreen(viewmodel::AgentViewModel& view_model, app::AssetManager& assets);

protected:
    void build_content(lv_obj_t* content) override;
    bool full_layout() const override { return true; }

private:
    static void submit_cb(lv_event_t* event);

    void apply_theme();
    void build_form(lv_obj_t* parent);
    void submit();
    void refresh_status();
    void refresh_error();

    viewmodel::AgentViewModel& agent_;
    app::AssetManager& assets_;

    lv_obj_t* panel_{nullptr};
    lv_obj_t* title_label_{nullptr};
    lv_obj_t* user_ta_{nullptr};
    lv_obj_t* pass_ta_{nullptr};
    lv_obj_t* submit_btn_{nullptr};
    lv_obj_t* submit_label_{nullptr};
    lv_obj_t* status_label_{nullptr};
    lv_obj_t* error_label_{nullptr};
    lv_obj_t* hint_label_{nullptr};
};

} // namespace screen
