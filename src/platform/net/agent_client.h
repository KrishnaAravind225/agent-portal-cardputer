/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform::agent {

// Configuration loaded from the application config file.
struct AgentConfig {
    std::string base_url{"http://localhost:8000"};
    std::string username;
    std::string password;
    std::string thread_prefix{"cardputer-"};
};

enum class EventType {
    LoginFinished,
    ThreadsLoaded,
    ThreadOpened,
    MessageSent,
    ReplyReceived,
    ConnectionState,
    Error,
};

// A single chat message parsed out of the agent stream.
struct ChatMessage {
    std::string role;         // "human", "ai", "tool"
    std::string text;         // text content
    std::string image_data_url; // data: URL for screenshot-style tool messages
};

struct AgentEvent {
    EventType type{EventType::Error};
    bool success{false};
    std::string error;

    // Login
    std::string token;

    // Threads
    std::vector<std::string> thread_ids;

    // Chat
    std::string thread_id;
    ChatMessage message;              // single message for MessageSent/ReplyReceived
    std::vector<ChatMessage> history; // full history for ThreadOpened
};

// Owns one worker thread that performs all blocking HTTP/WebSocket I/O. Public
// methods are thread-safe and enqueue tasks; the UI polls `poll_event()` from
// the LVGL thread and never blocks on network work. No detached threads are
// used, so destruction is deterministic.
class AgentClient {
public:
    AgentClient();
    ~AgentClient();

    AgentClient(const AgentClient&) = delete;
    AgentClient& operator=(const AgentClient&) = delete;

    void configure(const AgentConfig& config);
    AgentConfig config() const;

    bool logged_in() const;
    std::string token() const;

    // Starts the login request on the worker thread.
    void request_login(const std::string& username, const std::string& password);

    // Starts fetching threads (requires a token), filtered to config.thread_prefix.
    void request_threads();

    // Opens a thread: fetches history and connects the WebSocket.
    void request_open_thread(const std::string& thread_id);

    // Sends a user turn over the open WebSocket. When `attachment_base64` is
    // non-empty, it is sent as a top-level `image` or `audio` object
    // ({filename, mime_type, data}) per the server contract; `data` is raw
    // base64 with no data: prefix.
    void send_message(const std::string& thread_id,
                      const std::string& text,
                      const std::string& attachment_base64,
                      const std::string& attachment_kind,
                      const std::string& attachment_mime,
                      const std::string& attachment_filename);

    // Closes the WebSocket but keeps the token.
    void close_thread();

    // Pops one pending UI event. Returns false when the queue is empty.
    bool poll_event(AgentEvent& event);

    // True when the worker still considers the socket open.
    bool thread_connected() const;

    void shutdown();

private:
    void post(std::function<void()> task);
    void ensure_worker();
    void worker_loop();

    void post_event(AgentEvent event);

    // Blocking operations executed on the worker thread.
    void do_login(const std::string& username, const std::string& password);
    void do_fetch_threads();
    void do_open_thread(const std::string& thread_id);
    void do_send_message(const std::string& thread_id,
                         const std::string& text,
                         const std::string& attachment_base64,
                         const std::string& attachment_kind,
                         const std::string& attachment_mime,
                         const std::string& attachment_filename);

    mutable std::mutex config_mutex_;
    AgentConfig config_;

    std::thread worker_;
    std::mutex worker_mutex_;

    std::mutex task_mutex_;
    std::condition_variable task_cv_;
    std::deque<std::function<void()>> tasks_;
    bool stop_{false};

    mutable std::mutex token_mutex_;
    std::string token_;
    bool logged_in_{false};

    mutable std::mutex queue_mutex_;
    std::deque<AgentEvent> events_;

    mutable std::mutex state_mutex_;
    bool connected_{false};

    // Forward-declared implementation keeps sockets/TLS out of the header.
    struct Impl;
    Impl* impl_{nullptr};
};

} // namespace platform::agent
