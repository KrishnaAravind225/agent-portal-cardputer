/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "agent_client.h"

#include "codec.h"
#include "http_client.h"
#include "json.h"
#include "websocket_client.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace platform::agent {
namespace {

void client_log(const std::string& message) {
#if !defined(_WIN32)
    if (FILE* f = std::fopen("/tmp/agent_portal_media.log", "a")) {
        std::fprintf(f, "[send] %s\n", message.c_str());
        std::fclose(f);
    }
#else
    (void)message;
#endif
}

} // namespace

namespace {

constexpr int kHttpTimeoutMs = 15000;
constexpr int kWsConnectTimeoutMs = 10000;
constexpr int kWsReadTimeoutMs = 600;
constexpr std::size_t kMaxHistoryMessages = 40;

bool starts_with(const std::string& value, const std::string& prefix) {
    return value.size() >= prefix.size() && value.compare(0, prefix.size(), prefix) == 0;
}

std::string join_url(const std::string& base, const std::string& path) {
    if (base.empty()) {
        return path;
    }
    std::string out = base;
    if (!out.empty() && out.back() == '/') {
        out.pop_back();
    }
    if (!path.empty() && path.front() != '/') {
        out.push_back('/');
    }
    out += path;
    return out;
}

std::string ws_url_from_base(const std::string& base, const std::string& token) {
    std::string url = base;
    if (starts_with(url, "https://")) {
        url = "wss://" + url.substr(8);
    }
    else if (starts_with(url, "http://")) {
        url = "ws://" + url.substr(7);
    }
    if (!url.empty() && url.back() == '/') {
        url.pop_back();
    }
    url += "/ws?token=" + codec::url_encode(token);
    return url;
}

// Extracts the first text value from a multimodal content field.
std::string content_text(const json::Value& content) {
    if (content.is_string()) {
        return content.string_value();
    }
    if (content.is_array()) {
        for (std::size_t i = 0; i < content.size(); ++i) {
            const auto& block = content[i];
            if (block["type"].string_value("") == "text") {
                return block["text"].string_value();
            }
        }
    }
    return {};
}

std::string content_image(const json::Value& content) {
    if (content.is_array()) {
        for (std::size_t i = 0; i < content.size(); ++i) {
            const auto& block = content[i];
            if (block["type"].string_value("") == "image_url") {
                const auto& image = block["image_url"];
                if (image.is_string()) {
                    return image.string_value();
                }
                return image["url"].string_value();
            }
        }
    }
    return {};
}

ChatMessage parse_message(const json::Value& item) {
    ChatMessage message;
    message.role = item["type"].string_value("ai");
    const auto& content = item["content"];
    message.text = content_text(content);
    message.image_data_url = content_image(content);
    return message;
}

} // namespace

struct AgentClient::Impl {
    net::WebSocketClient ws;
    std::string open_thread_id;
};

AgentClient::AgentClient() : impl_(new Impl()) {}

AgentClient::~AgentClient() {
    shutdown();
    delete impl_;
    impl_ = nullptr;
}

void AgentClient::configure(const AgentConfig& config) {
    std::lock_guard<std::mutex> lock(config_mutex_);
    config_ = config;
}

AgentConfig AgentClient::config() const {
    std::lock_guard<std::mutex> lock(config_mutex_);
    return config_;
}

bool AgentClient::logged_in() const {
    std::lock_guard<std::mutex> lock(token_mutex_);
    return logged_in_;
}

std::string AgentClient::token() const {
    std::lock_guard<std::mutex> lock(token_mutex_);
    return token_;
}

bool AgentClient::thread_connected() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return connected_;
}

void AgentClient::ensure_worker() {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    if (worker_.joinable()) {
        return;
    }
    {
        std::lock_guard<std::mutex> task_lock(task_mutex_);
        stop_ = false;
    }
    worker_ = std::thread(&AgentClient::worker_loop, this);
}

void AgentClient::post(std::function<void()> task) {
    ensure_worker();
    {
        std::lock_guard<std::mutex> lock(task_mutex_);
        if (stop_) {
            return;
        }
        tasks_.push_back(std::move(task));
    }
    task_cv_.notify_one();
}

void AgentClient::request_login(const std::string& username, const std::string& password) {
    post([this, username, password]() { do_login(username, password); });
}

void AgentClient::request_threads() {
    post([this]() { do_fetch_threads(); });
}

void AgentClient::request_open_thread(const std::string& thread_id) {
    post([this, thread_id]() { do_open_thread(thread_id); });
}

void AgentClient::send_message(const std::string& thread_id,
                               const std::string& text,
                               const std::string& attachment_base64,
                               const std::string& attachment_kind,
                               const std::string& attachment_mime,
                               const std::string& attachment_filename) {
    post([this, thread_id, text, attachment_base64, attachment_kind, attachment_mime,
          attachment_filename]() {
        do_send_message(thread_id, text, attachment_base64, attachment_kind, attachment_mime,
                        attachment_filename);
    });
}

void AgentClient::close_thread() {
    post([this]() {
        if (impl_) {
            impl_->ws.close();
            impl_->open_thread_id.clear();
        }
        std::lock_guard<std::mutex> lock(state_mutex_);
        connected_ = false;
    });
}

bool AgentClient::poll_event(AgentEvent& event) {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    if (events_.empty()) {
        return false;
    }
    event = std::move(events_.front());
    events_.pop_front();
    return true;
}

void AgentClient::post_event(AgentEvent event) {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    // Bound the queue so a stalled UI cannot grow memory without limit.
    if (events_.size() >= 256) {
        events_.pop_front();
    }
    events_.push_back(std::move(event));
}

void AgentClient::worker_loop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(task_mutex_);
            task_cv_.wait(lock, [this]() { return stop_ || !tasks_.empty(); });
            if (stop_) {
                break;
            }
            task = std::move(tasks_.front());
            tasks_.pop_front();
        }
        if (task) {
            task();
        }
    }
}

void AgentClient::do_login(const std::string& username, const std::string& password) {
    AgentConfig config;
    {
        std::lock_guard<std::mutex> lock(config_mutex_);
        config = config_;
    }

    json::Value body;
    body.set("username", username);
    body.set("password", password);

    const auto response = net::http_request("POST",
                                            join_url(config.base_url, "/api/auth/login"),
                                            body.dump(),
                                            "application/json",
                                            std::string(),
                                            kHttpTimeoutMs);

    AgentEvent event;
    event.type = EventType::LoginFinished;
    if (!response.success) {
        event.error = response.error;
        post_event(std::move(event));
        return;
    }

    json::Value payload = json::parse_or_null(response.body);
    const std::string access_token = payload["access_token"].string_value();
    if (response.status_code != 200 || access_token.empty()) {
        event.error = payload["detail"].string_value("login failed");
        post_event(std::move(event));
        return;
    }

    {
        std::lock_guard<std::mutex> lock(token_mutex_);
        token_ = access_token;
        logged_in_ = true;
    }
    event.success = true;
    event.token = access_token;
    post_event(std::move(event));
}

void AgentClient::do_fetch_threads() {
    AgentConfig config;
    {
        std::lock_guard<std::mutex> lock(config_mutex_);
        config = config_;
    }
    const std::string token = this->token();

    AgentEvent event;
    event.type = EventType::ThreadsLoaded;

    const auto response = net::http_request("GET",
                                            join_url(config.base_url, "/api/threads"),
                                            std::string(),
                                            "application/json",
                                            token,
                                            kHttpTimeoutMs);
    if (!response.success) {
        event.error = response.error;
        post_event(std::move(event));
        return;
    }
    if (response.status_code != 200) {
        event.error = "threads request failed (" + std::to_string(response.status_code) + ")";
        post_event(std::move(event));
        return;
    }

    json::Value payload = json::parse_or_null(response.body);
    const auto& threads = payload["threads"];
    for (std::size_t i = 0; i < threads.size(); ++i) {
        const std::string id = threads[i]["thread_id"].string_value();
        if (id.empty()) {
            continue;
        }
        if (!config.thread_prefix.empty() && !starts_with(id, config.thread_prefix)) {
            continue;
        }
        event.thread_ids.push_back(id);
    }

    event.success = true;
    post_event(std::move(event));
}

void AgentClient::do_open_thread(const std::string& thread_id) {
    AgentConfig config;
    {
        std::lock_guard<std::mutex> lock(config_mutex_);
        config = config_;
    }
    const std::string token = this->token();

    AgentEvent event;
    event.type = EventType::ThreadOpened;
    event.thread_id = thread_id;

    // Fetch existing history.
    const auto response = net::http_request("GET",
                                            join_url(config.base_url, "/api/thread/" +
                                                                         codec::url_encode(thread_id)),
                                            std::string(),
                                            "application/json",
                                            token,
                                            kHttpTimeoutMs);
    if (response.success && response.status_code == 200) {
        json::Value payload = json::parse_or_null(response.body);
        if (payload.is_array()) {
            const std::size_t start =
                payload.size() > kMaxHistoryMessages ? payload.size() - kMaxHistoryMessages : 0;
            for (std::size_t i = start; i < payload.size(); ++i) {
                const auto message = parse_message(payload[i]);
                if (message.text.empty() && message.image_data_url.empty()) {
                    continue;
                }
                event.history.push_back(message);
            }
        }
    }

    // Connect the WebSocket for this thread.
    if (impl_) {
        std::string error;
        if (!impl_->ws.connect(ws_url_from_base(config.base_url, token),
                               kWsConnectTimeoutMs,
                               error)) {
            event.success = false;
            event.error = "websocket connect failed: " + error;
            post_event(std::move(event));
            return;
        }
        impl_->open_thread_id = thread_id;
        std::lock_guard<std::mutex> lock(state_mutex_);
        connected_ = true;
    }

    event.success = true;
    post_event(std::move(event));
}

void AgentClient::do_send_message(const std::string& thread_id,
                                  const std::string& text,
                                  const std::string& attachment_base64,
                                  const std::string& attachment_kind,
                                  const std::string& attachment_mime,
                                  const std::string& attachment_filename) {
    if (!impl_ || impl_->open_thread_id != thread_id) {
        AgentEvent error;
        error.type = EventType::ReplyReceived;
        error.thread_id = thread_id;
        error.error = "websocket is not open for this thread";
        post_event(std::move(error));
        return;
    }

    json::Value body;
    body.set("thread_id", thread_id);
    body.set("message", text);

    // Attachments are top-level objects per the server contract:
    //   image / audio / document = { filename, mime_type, data }
    // where data is raw base64 with no data: prefix. Audio's transcript
    // replaces `message` server-side, so message may be empty for audio.
    if (!attachment_base64.empty()) {
        json::Value attachment;
        attachment.set("filename", attachment_filename);
        attachment.set("mime_type", attachment_mime);
        attachment.set("data", attachment_base64);
        body.set(attachment_kind, std::move(attachment));
    }

    std::string error;
    const std::string frame_json = body.dump();
    client_log("send thread=" + thread_id + " kind=" + attachment_kind +
               " b64_len=" + std::to_string(attachment_base64.size()) +
               " mime=" + attachment_mime + " name=" + attachment_filename +
               " data_prefix=" + attachment_base64.substr(0, 12) +
               " frame_bytes=" + std::to_string(frame_json.size()));
    if (!impl_->ws.send_text(frame_json, error)) {
        AgentEvent failure;
        failure.type = EventType::ReplyReceived;
        failure.thread_id = thread_id;
        failure.error = error;
        client_log("send FAILED: " + error);
        post_event(std::move(failure));
        std::lock_guard<std::mutex> lock(state_mutex_);
        connected_ = false;
        return;
    }
    client_log("send OK, waiting for reply");

    // Stream replies. Audio turns are transcribed server-side (Whisper) and can
    // take a while to produce the first real message, so we keep the long
    // patience until a chunk actually carries messages; only then do we exit
    // after a short idle window.
    int idle_rounds = 0;
    bool got_message = false;
    const int idle_after_message = 8;    // ~4.8 s quiet after a real reply = done
    const int idle_before_message = 180; // ~108 s waiting for the first message
    while (idle_rounds < (got_message ? idle_after_message : idle_before_message)) {
        std::string payload;
        bool timed_out = false;
        std::string read_error;
        if (!impl_->ws.receive_text(payload, kWsReadTimeoutMs, timed_out, read_error)) {
            if (timed_out) {
                ++idle_rounds;
                continue;
            }
            std::lock_guard<std::mutex> lock(state_mutex_);
            connected_ = false;
            break;
        }
        idle_rounds = 0;
        // Clamp the logged chunk so huge frames don't flood the log.
        client_log("recv chunk bytes=" + std::to_string(payload.size()) +
                   (payload.size() <= 200 ? (" body=" + payload) : std::string()));

        json::Value chunk = json::parse_or_null(payload);
        const auto& data = chunk["data"];
        if (!data.is_object()) {
            // Ack/keepalive without payload - keep waiting.
            client_log("recv chunk has no data object (keep waiting)");
            continue;
        }
        for (std::size_t node_index = 0; node_index < data.size(); ++node_index) {
            const auto& node = data.object_items()[node_index].second;
            for (const char* key : {"ai_messages", "tool_messages", "human_messages"}) {
                const auto& messages = node[key];
                for (std::size_t i = 0; i < messages.size(); ++i) {
                    const auto message = parse_message(messages[i]);
                    if (message.text.empty() && message.image_data_url.empty()) {
                        continue;
                    }
                    got_message = true; // a real reply arrived; shorten patience
                    AgentEvent reply;
                    reply.type = EventType::ReplyReceived;
                    reply.thread_id = thread_id;
                    reply.message = message;
                    reply.success = true;
                    post_event(std::move(reply));
                }
            }
        }
    }
}

void AgentClient::shutdown() {
    {
        std::lock_guard<std::mutex> lock(task_mutex_);
        stop_ = true;
        tasks_.clear();
    }
    task_cv_.notify_all();
    if (impl_) {
        impl_->ws.close();
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(state_mutex_);
    connected_ = false;
}

} // namespace platform::agent
