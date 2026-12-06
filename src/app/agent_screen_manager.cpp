/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "agent_screen_manager.h"

#include "agent_chat_screen.h"
#include "agent_login_screen.h"
#include "agent_threads_screen.h"

namespace app {
namespace {

void flush_requested_page_async(void* user_data) {
    auto* manager = static_cast<AgentScreenManager*>(user_data);
    if (manager) {
        manager->flush_requested_page();
    }
}

void current_page_observer(lv_observer_t* observer, lv_subject_t* subject) {
    auto* manager = static_cast<AgentScreenManager*>(lv_observer_get_target(observer));
    if (!manager) {
        return;
    }
    manager->request_page(static_cast<model::AgentPage>(lv_subject_get_int(subject)));
}

} // namespace

AgentScreenManager::AgentScreenManager(viewmodel::AgentViewModel& view_model, AssetManager& assets)
    : view_model_(view_model), assets_(assets) {}

AgentScreenManager::~AgentScreenManager() {
    lv_async_call_cancel(flush_requested_page_async, this);

    if (page_observer_) {
        lv_observer_remove(page_observer_);
        page_observer_ = nullptr;
    }
}

void AgentScreenManager::start() {
    if (page_observer_) {
        return;
    }
    page_observer_ = lv_subject_add_observer_with_target(view_model_.page_subject(),
                                                         current_page_observer,
                                                         this,
                                                         nullptr);
    // Load the initial page immediately.
    show_page(static_cast<model::AgentPage>(lv_subject_get_int(view_model_.page_subject())));
}

void AgentScreenManager::request_page(model::AgentPage page) {
    requested_page_ = page;
    if (page_switch_scheduled_) {
        return;
    }
    page_switch_scheduled_ = lv_async_call(flush_requested_page_async, this) == LV_RESULT_OK;
}

void AgentScreenManager::flush_requested_page() {
    page_switch_scheduled_ = false;
    if (has_loaded_page_ && requested_page_ == loaded_page_) {
        return;
    }
    show_page(requested_page_);
}

lv_obj_t* AgentScreenManager::current_screen() const {
    return current_screen_ ? current_screen_->root() : nullptr;
}

void AgentScreenManager::show_page(model::AgentPage page) {
    std::unique_ptr<screen::BaseScreen> next_screen;
    switch (page) {
        case model::AgentPage::Threads:
            next_screen = std::make_unique<screen::AgentThreadsScreen>(view_model_, assets_);
            break;
        case model::AgentPage::Chat:
            next_screen = std::make_unique<screen::AgentChatScreen>(view_model_, assets_);
            break;
        case model::AgentPage::Login:
        default:
            next_screen = std::make_unique<screen::AgentLoginScreen>(view_model_, assets_);
            break;
    }
    load_screen(std::move(next_screen));
    loaded_page_ = page;
    has_loaded_page_ = true;
}

void AgentScreenManager::load_screen(std::unique_ptr<screen::BaseScreen> next_screen) {
    if (!next_screen || !next_screen->root()) {
        return;
    }
    lv_screen_load(next_screen->root());
    current_screen_ = std::move(next_screen);
}

} // namespace app
