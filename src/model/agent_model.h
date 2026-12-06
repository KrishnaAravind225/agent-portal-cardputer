/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace model {

enum class AgentPage {
    Login = 0,
    Threads = 1,
    Chat = 2,
};

struct AttachmentChip {
    enum class Kind {
        Photo,
        Audio,
    };
    Kind kind{Kind::Photo};
    std::string label;
    std::string filename;  // e.g. "photo.jpg" / "recording.wav"
    std::string mime;      // e.g. "image/jpeg" / "audio/wav"
    std::string data;      // raw base64 bytes (no data: prefix) for transport
};

class AgentModel {
public:
    // Session state.
    bool logged_in() const { return logged_in_; }
    void set_logged_in(bool value) { logged_in_ = value; }

    const std::string& username() const { return username_; }
    void set_username(std::string value) { username_ = std::move(value); }

    const std::string& server_url() const { return server_url_; }
    void set_server_url(std::string value) { server_url_ = std::move(value); }

    const std::string& thread_prefix() const { return thread_prefix_; }
    void set_thread_prefix(std::string value) { thread_prefix_ = std::move(value); }

    const std::string& active_thread() const { return active_thread_; }
    void set_active_thread(std::string value) { active_thread_ = std::move(value); }

    // Thread list state.
    const std::vector<std::string>& threads() const { return threads_; }
    void set_threads(std::vector<std::string> value) { threads_ = std::move(value); }

    bool busy() const { return busy_; }
    void set_busy(bool value) { busy_ = value; }

    bool connected() const { return connected_; }
    void set_connected(bool value) { connected_ = value; }

    // Composer state.
    const std::string& draft() const { return draft_; }
    void set_draft(std::string value) { draft_ = std::move(value); }

    const std::vector<AttachmentChip>& attachments() const { return attachments_; }
    void add_attachment(AttachmentChip chip) { attachments_.push_back(std::move(chip)); }
    void clear_attachments() { attachments_.clear(); }
    void remove_last_attachment() {
        if (!attachments_.empty()) {
            attachments_.pop_back();
        }
    }

    std::string new_thread_id() const;

private:
    bool logged_in_{false};
    bool busy_{false};
    bool connected_{false};
    std::string username_;
    std::string server_url_;
    std::string thread_prefix_{"cardputer-"};
    std::string active_thread_;
    std::string draft_;
    std::vector<std::string> threads_;
    std::vector<AttachmentChip> attachments_;
};

struct ChatLine {
    std::string role;  // "human", "ai", "tool"
    std::string text;
    std::string image_data_url;
};

} // namespace model
