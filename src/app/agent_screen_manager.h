/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "agent_model.h"
#include "agent_viewmodel.h"
#include "asset_manager.h"
#include "base_screen.h"

#include <memory>

namespace screen {
class AgentLoginScreen;
class AgentThreadsScreen;
class AgentChatScreen;
} // namespace screen

namespace app {

class AgentScreenManager {
public:
    AgentScreenManager(viewmodel::AgentViewModel& view_model, AssetManager& assets);
    ~AgentScreenManager();

    AgentScreenManager(const AgentScreenManager&) = delete;
    AgentScreenManager& operator=(const AgentScreenManager&) = delete;

    void start();
    void request_page(model::AgentPage page);
    void flush_requested_page();
    lv_obj_t* current_screen() const;

private:
    void load_screen(std::unique_ptr<screen::BaseScreen> next_screen);
    void show_page(model::AgentPage page);

    viewmodel::AgentViewModel& view_model_;
    AssetManager& assets_;
    std::unique_ptr<screen::BaseScreen> current_screen_;
    lv_observer_t* page_observer_{nullptr};
    model::AgentPage requested_page_{model::AgentPage::Login};
    model::AgentPage loaded_page_{model::AgentPage::Login};
    bool has_loaded_page_{false};
    bool page_switch_scheduled_{false};
};

} // namespace app
