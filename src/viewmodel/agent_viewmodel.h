/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "agent_client.h"
#include "agent_model.h"
#include "base_viewmodel.h"
#include "subjects.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace viewmodel {

class AgentViewModel {
public:
    AgentViewModel();
    ~AgentViewModel();

    AgentViewModel(const AgentViewModel&) = delete;
    AgentViewModel& operator=(const AgentViewModel&) = delete;

    // --- Subjects observed by the view layer ---
    lv_subject_t* page_subject();            // model::AgentPage value
    lv_subject_t* connection_subject();     // 0 idle, 1 busy
    lv_subject_t* status_subject();         // short status line
    lv_subject_t* thread_count_subject();   // number of cardputer-* threads
    lv_subject_t* chat_revision_subject();  // bumped whenever chat lines change
    lv_subject_t* composer_empty_subject(); // 1 when the composer has no text/attachment
    lv_subject_t* attachment_count_subject();
    lv_subject_t* error_subject();          // last error text (may be empty)

    // --- Navigation ---
    model::AgentPage page() const;
    void show_login();
    void show_threads();
    void show_chat();
    void return_to_threads();

    // --- Session actions ---
    void login(const std::string& username, const std::string& password);
    void refresh_threads();
    bool logged_in() const;

    // Credentials pre-filled from the config file, if any.
    std::string prefilled_username() const;
    std::string prefilled_password() const;
    bool has_prefilled_credentials() const;

    // Called after a successful login so the app can persist credentials.
    void set_credentials_saved_callback(std::function<void(const std::string&,
                                                           const std::string&)> callback);

    // --- Thread actions ---
    void open_thread(const std::string& thread_id);
    void new_thread();
    const std::vector<std::string>& threads() const;
    const std::string& active_thread() const;

    // --- Chat actions ---
    void send_text(const std::string& text);
    void capture_photo();
    // Mic flow: start_recording -> stop_recording (produces a pending clip)
    // -> play_recording (review) -> send_text sends the pending clip.
    void start_voice_recording();
    void stop_voice_recording();
    void play_voice_recording();
    bool recording_in_progress() const;
    bool has_pending_recording() const;
    lv_subject_t* recording_subject();       // 0 idle, 1 recording
    lv_subject_t* pending_audio_subject();   // 1 when a recorded clip is ready
    void set_draft(const std::string& text);
    void clear_attachments();
    void remove_last_attachment();

    const std::vector<model::ChatLine>& chat_lines() const;
    const std::vector<model::AttachmentChip>& attachments() const;
    const std::string& status() const;
    const std::string& last_error() const;

    // Called once per frame by the application loop. Drains worker events into
    // UI state. Cheap when the queue is empty.
    void pump();

    platform::agent::AgentClient& client();

    // Shared base view model used by the screen/title/nav widgets.
    BaseViewModel& base_view_model() { return base_view_model_; }
    const BaseViewModel& base_view_model() const { return base_view_model_; }

private:
    void apply_event(const platform::agent::AgentEvent& event);
    void append_line(const model::ChatLine& line);
    void set_status(const std::string& text);
    void set_error(const std::string& text);
    void publish_composer_state();

    model::AgentModel model_;
    platform::agent::AgentClient client_;
    BaseViewModel base_view_model_;
    reactive::IntSubject page_subject_{static_cast<int32_t>(model::AgentPage::Login)};
    reactive::IntSubject connection_subject_{0};
    reactive::StringSubject<96> status_subject_{""};
    reactive::IntSubject thread_count_subject_{0};
    reactive::IntSubject chat_revision_subject_{0};
    reactive::IntSubject composer_empty_subject_{1};
    reactive::IntSubject attachment_count_subject_{0};
    reactive::StringSubject<160> error_subject_{""};
    reactive::IntSubject recording_subject_{0};
    reactive::IntSubject pending_audio_subject_{0};

    std::vector<model::ChatLine> chat_lines_;
    std::string status_{"Sign in to continue"};
    std::string last_error_;
    std::string pending_password_;
    std::function<void(const std::string&, const std::string&)> credentials_saved_callback_;
};

} // namespace viewmodel
