/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "agent_viewmodel.h"

#include "codec.h"
#include "media_capture.h"

#include <algorithm>
#include <cctype>

namespace viewmodel {
namespace {

constexpr std::size_t kMaxChatLines = 60;

std::string trim_copy(std::string value) {
    const auto not_space = [](unsigned char c) { return std::isspace(c) == 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    return value;
}

} // namespace

AgentViewModel::AgentViewModel() = default;

AgentViewModel::~AgentViewModel() {
    client_.shutdown();
}

platform::agent::AgentClient& AgentViewModel::client() {
    return client_;
}

// --- Subjects ---------------------------------------------------------------

lv_subject_t* AgentViewModel::page_subject() { return page_subject_.native(); }
lv_subject_t* AgentViewModel::connection_subject() { return connection_subject_.native(); }
lv_subject_t* AgentViewModel::status_subject() { return status_subject_.native(); }
lv_subject_t* AgentViewModel::thread_count_subject() { return thread_count_subject_.native(); }
lv_subject_t* AgentViewModel::chat_revision_subject() { return chat_revision_subject_.native(); }
lv_subject_t* AgentViewModel::composer_empty_subject() { return composer_empty_subject_.native(); }
lv_subject_t* AgentViewModel::attachment_count_subject() { return attachment_count_subject_.native(); }
lv_subject_t* AgentViewModel::error_subject() { return error_subject_.native(); }

// --- Navigation ------------------------------------------------------------

model::AgentPage AgentViewModel::page() const {
    return static_cast<model::AgentPage>(page_subject_.value());
}

void AgentViewModel::show_login() {
    page_subject_.set(static_cast<int32_t>(model::AgentPage::Login));
}

void AgentViewModel::show_threads() {
    if (!model_.logged_in()) {
        show_login();
        return;
    }
    page_subject_.set(static_cast<int32_t>(model::AgentPage::Threads));
    refresh_threads();
}

void AgentViewModel::show_chat() {
    page_subject_.set(static_cast<int32_t>(model::AgentPage::Chat));
}

void AgentViewModel::return_to_threads() {
    // Go back to the list without forcing a reload; the observer will switch
    // screens and the threads screen calls refresh on its own.
    if (!model_.logged_in()) {
        show_login();
        return;
    }
    page_subject_.set(static_cast<int32_t>(model::AgentPage::Threads));
}

void AgentViewModel::login(const std::string& username, const std::string& password) {
    const std::string trimmed_user = trim_copy(username);
    if (trimmed_user.empty() || password.empty()) {
        set_error("Enter username and password");
        return;
    }

    model_.set_username(trimmed_user);
    pending_password_ = password; // remembered to save on success
    model_.set_busy(true);
    set_error("");
    set_status("Signing in...");
    connection_subject_.set(1);
    client_.request_login(trimmed_user, password);
}

void AgentViewModel::refresh_threads() {
    model_.set_busy(true);
    set_status("Loading threads...");
    connection_subject_.set(1);
    client_.request_threads();
}

bool AgentViewModel::logged_in() const {
    return model_.logged_in();
}

std::string AgentViewModel::prefilled_username() const {
    return client_.config().username;
}

std::string AgentViewModel::prefilled_password() const {
    return client_.config().password;
}

bool AgentViewModel::has_prefilled_credentials() const {
    const auto config = client_.config();
    return !config.username.empty() && !config.password.empty();
}

void AgentViewModel::set_credentials_saved_callback(
    std::function<void(const std::string&, const std::string&)> callback) {
    credentials_saved_callback_ = std::move(callback);
}

// --- Threads ---------------------------------------------------------------

void AgentViewModel::open_thread(const std::string& thread_id) {
    model_.set_active_thread(thread_id);
    chat_lines_.clear();
    chat_revision_subject_.set(chat_revision_subject_.value() + 1);
    model_.set_busy(true);
    set_status("Opening " + thread_id + "...");
    connection_subject_.set(1);
    client_.request_open_thread(thread_id);
}

void AgentViewModel::new_thread() {
    const std::string thread_id = model_.new_thread_id();
    model_.set_active_thread(thread_id);
    chat_lines_.clear();
    chat_revision_subject_.set(chat_revision_subject_.value() + 1);
    set_status("New conversation");
    set_error("");
    // A brand new thread has no history yet; open it to establish the socket.
    open_thread(thread_id);
}

const std::vector<std::string>& AgentViewModel::threads() const {
    return model_.threads();
}

const std::string& AgentViewModel::active_thread() const {
    return model_.active_thread();
}

// --- Chat ------------------------------------------------------------------

void AgentViewModel::send_text(const std::string& text) {
    if (model_.active_thread().empty()) {
        set_error("Open or create a conversation first");
        return;
    }
    const std::string trimmed = trim_copy(text);
    if (trimmed.empty() && model_.attachments().empty()) {
        return;
    }

    std::string display = trimmed;
    std::string attachment_b64;
    std::string attachment_kind;
    std::string attachment_mime;
    std::string attachment_filename;

    // Send the first attachment as a top-level image/audio object. (The
    // composer holds at most one attachment in normal use.)
    if (!model_.attachments().empty()) {
        const auto& chip = model_.attachments().front();
        attachment_b64 = chip.data;
        attachment_kind =
            chip.kind == model::AttachmentChip::Kind::Photo ? "image" : "audio";
        attachment_mime = chip.mime;
        attachment_filename = chip.filename;
        if (!display.empty()) {
            display += " ";
        }
        display += "[" + chip.label + " attached]";
    }

    model_.set_busy(true);
    model_.set_connected(true);
    connection_subject_.set(1);
    set_error("");
    set_status("Agent is thinking...");

    // Show the user's turn immediately; the reply arrives via the event pump.
    model::ChatLine line;
    line.role = "human";
    line.text = display.empty() ? "[attachment]" : display;
    chat_lines_.push_back(line);
    if (chat_lines_.size() > kMaxChatLines) {
        chat_lines_.erase(chat_lines_.begin(),
                          chat_lines_.begin() + (chat_lines_.size() - kMaxChatLines));
    }
    chat_revision_subject_.set(chat_revision_subject_.value() + 1);
    model_.set_busy(true);

    client_.send_message(model_.active_thread(), trimmed, attachment_b64, attachment_kind,
                         attachment_mime, attachment_filename);
    model_.clear_attachments();
    pending_audio_subject_.set(0);
    publish_composer_state();
}

void AgentViewModel::capture_photo() {
    if (!platform::media::camera_supported()) {
        set_error("Camera capture is unavailable on this build");
        return;
    }
    set_status("Capturing photo...");
    connection_subject_.set(1);
    const auto result = platform::media::capture_photo(4000);
    connection_subject_.set(model_.busy() ? 1 : 0);
    if (!result.success) {
        set_error("Photo failed: " + result.error);
        return;
    }

    model::AttachmentChip chip;
    chip.kind = model::AttachmentChip::Kind::Photo;
    chip.label = "photo";
    chip.filename = (result.mime == "image/png") ? "photo.png" : "photo.jpg";
    chip.mime = result.mime;
    chip.data = platform::codec::base64_encode(result.data);
    // Keep the composer light: photos are the largest attachment type.
    if (chip.data.size() > 600000) {
        set_error("Photo too large to attach");
        return;
    }
    model_.add_attachment(std::move(chip));
    set_status("Photo attached");
    publish_composer_state();
}

void AgentViewModel::start_voice_recording() {
    if (!platform::media::microphone_supported()) {
        set_error("Microphone capture is unavailable on this build");
        return;
    }
    if (pending_audio_subject_.value()) {
        // Starting a new recording discards any un-sent clip.
        model_.clear_attachments();
        pending_audio_subject_.set(0);
        publish_composer_state();
    }
    // Show feedback immediately; the first probe may take ~1-2 s.
    set_status("Starting microphone...");
    set_error("");
    if (!platform::media::start_recording()) {
        set_error("No microphone input found (check the audio device)");
        set_status("Ready");
        recording_subject_.set(0);
        return;
    }
    set_error("");
    set_status("Recording... tap STOP when done");
    recording_subject_.set(1);
}

void AgentViewModel::stop_voice_recording() {
    // Always attempt to stop and collect whatever was recorded, even if the
    // platform reports the recorder already finished (avoids a stuck STOP).
    if (!recording_subject_.value() && !platform::media::recording_active()) {
        recording_subject_.set(0);
        return;
    }
    int recorded_ms = 0;
    const auto result = platform::media::stop_and_get_wav(&recorded_ms);
    recording_subject_.set(0);
    if (!result.success) {
        set_error("Recording failed: " + result.error);
        set_status("Ready");
        publish_composer_state();
        return;
    }

    model::AttachmentChip chip;
    chip.kind = model::AttachmentChip::Kind::Audio;
    chip.label = "audio";
    chip.filename = result.filename;
    chip.mime = result.mime;
    const auto& bytes = result.audio.empty() ? result.wav : result.audio;
    chip.data = platform::codec::base64_encode(bytes);
    if (chip.data.size() > 900000) {
        set_error("Audio clip too large to attach");
        set_status("Ready");
        return;
    }
    model_.add_attachment(std::move(chip));
    pending_audio_subject_.set(1);
    set_status("Voice clip ready - PLAY to review, or Send");
    publish_composer_state();
}

void AgentViewModel::play_voice_recording() {
    if (!pending_audio_subject_.value() || model_.attachments().empty()) {
        set_error("No recorded clip to play");
        return;
    }
    const auto& chip = model_.attachments().back();
    std::vector<uint8_t> wav;
    if (!platform::codec::base64_decode(chip.data, wav)) {
        set_error("Could not decode recorded clip");
        return;
    }
    set_status("Playing...");
    std::string error;
    if (!platform::media::play_wav(wav, error)) {
        set_error("Playback failed: " + error);
        return;
    }
    set_status("Voice clip ready - PLAY to review, or Send");
}

bool AgentViewModel::recording_in_progress() const {
    // Drive UI state from our own flag so the button and the click handler never
    // disagree (the platform recorder can stop on its own, e.g. 120 s cap).
    return recording_subject_.value() != 0;
}

bool AgentViewModel::has_pending_recording() const {
    return pending_audio_subject_.value() != 0;
}

lv_subject_t* AgentViewModel::recording_subject() {
    return recording_subject_.native();
}

lv_subject_t* AgentViewModel::pending_audio_subject() {
    return pending_audio_subject_.native();
}

void AgentViewModel::set_draft(const std::string& text) {
    model_.set_draft(text);
    publish_composer_state();
}

void AgentViewModel::clear_attachments() {
    model_.clear_attachments();
    pending_audio_subject_.set(0);
    publish_composer_state();
}

void AgentViewModel::remove_last_attachment() {
    model_.remove_last_attachment();
    publish_composer_state();
}

const std::vector<model::ChatLine>& AgentViewModel::chat_lines() const {
    return chat_lines_;
}

const std::vector<model::AttachmentChip>& AgentViewModel::attachments() const {
    return model_.attachments();
}

const std::string& AgentViewModel::status() const {
    return status_;
}

const std::string& AgentViewModel::last_error() const {
    return last_error_;
}

// --- Event pump ------------------------------------------------------------

void AgentViewModel::pump() {
    platform::agent::AgentEvent event;
    while (client_.poll_event(event)) {
        apply_event(event);
    }
}

void AgentViewModel::apply_event(const platform::agent::AgentEvent& event) {
    using platform::agent::EventType;

    switch (event.type) {
        case EventType::LoginFinished: {
            model_.set_busy(false);
            connection_subject_.set(0);
            if (event.success) {
                model_.set_logged_in(true);
                set_error("");
                set_status("Signed in");
                // Remember the credentials so the next launch auto-signs in.
                if (credentials_saved_callback_ && !pending_password_.empty()) {
                    credentials_saved_callback_(model_.username(), pending_password_);
                }
                show_threads();
            }
            else {
                set_error("Login failed: " + event.error);
                set_status("Sign in to continue");
            }
            break;
        }
        case EventType::ThreadsLoaded: {
            model_.set_busy(false);
            connection_subject_.set(0);
            if (event.success) {
                model_.set_threads(event.thread_ids);
                thread_count_subject_.set(static_cast<int32_t>(event.thread_ids.size()));
                if (event.thread_ids.empty()) {
                    set_status("No conversations yet");
                }
                else {
                    set_status(std::to_string(event.thread_ids.size()) + " conversation(s)");
                }
            }
            else {
                set_error("Threads failed: " + event.error);
            }
            break;
        }
        case EventType::ThreadOpened: {
            model_.set_busy(false);
            connection_subject_.set(0);
            if (event.success) {
                chat_lines_.clear();
                for (const auto& line : event.history) {
                    model::ChatLine chat_line;
                    chat_line.role = line.role;
                    chat_line.text = line.text;
                    chat_line.image_data_url = line.image_data_url;
                    chat_lines_.push_back(std::move(chat_line));
                }
                chat_revision_subject_.set(chat_revision_subject_.value() + 1);
                model_.set_connected(true);
                set_status("Connected");
                show_chat();
            }
            else {
                // The backend may not know a brand-new thread id yet. Keep the
                // chat view open so the first message can create it server-side.
                model_.set_connected(false);
                set_status(event.error.empty() ? "Socket unavailable" : event.error);
                set_error("Connect failed: " + event.error);
                show_chat();
            }
            break;
        }
        case EventType::MessageSent: {
            model::ChatLine line;
            line.role = "human";
            line.text = event.message.text;
            line.image_data_url = event.message.image_data_url;
            append_line(line);
            break;
        }
        case EventType::ReplyReceived: {
            if (!event.success && !event.error.empty()) {
                set_error("Reply failed: " + event.error);
                model_.set_busy(false);
                connection_subject_.set(0);
                break;
            }
            model::ChatLine line;
            line.role = event.message.role;
            line.text = event.message.text;
            line.image_data_url = event.message.image_data_url;
            append_line(line);
            break;
        }
        case EventType::ConnectionState: {
            model_.set_connected(event.success);
            break;
        }
        case EventType::Error: {
            model_.set_busy(false);
            connection_subject_.set(0);
            set_error(event.error);
            break;
        }
    }
}

void AgentViewModel::append_line(const model::ChatLine& line) {
    chat_lines_.push_back(line);
    if (chat_lines_.size() > kMaxChatLines) {
        chat_lines_.erase(chat_lines_.begin(),
                          chat_lines_.begin() + (chat_lines_.size() - kMaxChatLines));
    }
    chat_revision_subject_.set(chat_revision_subject_.value() + 1);
    model_.set_busy(false);
    model_.set_connected(true);
    connection_subject_.set(0);
    set_status("Connected");
}

void AgentViewModel::set_status(const std::string& text) {
    status_ = text;
    status_subject_.set(status_.c_str());
}

void AgentViewModel::set_error(const std::string& text) {
    last_error_ = text;
    error_subject_.set(text.c_str());
}

void AgentViewModel::publish_composer_state() {
    const bool empty = model_.draft().empty() && model_.attachments().empty();
    composer_empty_subject_.set(empty ? 1 : 0);
    attachment_count_subject_.set(static_cast<int32_t>(model_.attachments().size()));
}

} // namespace viewmodel
