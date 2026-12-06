/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform::net {

// Minimal blocking RFC 6455 client sufficient for JSON text frames.
// All calls are blocking with timeouts and are meant to run on a worker thread.
class WebSocketClient {
public:
    WebSocketClient();
    ~WebSocketClient();

    WebSocketClient(const WebSocketClient&) = delete;
    WebSocketClient& operator=(const WebSocketClient&) = delete;

    // Connects to ws:// or wss:// URLs. `timeout_ms` bounds the TCP connect
    // and TLS handshake.
    bool connect(const std::string& url, int timeout_ms, std::string& error);
    void close();
    bool connected() const { return connected_; }

    bool send_text(const std::string& text, std::string& error);
    bool send_ping(std::string& error);

    // Reads the next complete text payload. Returns false on close/error or
    // timeout; `timed_out` distinguishes a timeout from a hard failure.
    bool receive_text(std::string& text, int timeout_ms, bool& timed_out, std::string& error);

    // Sends a binary frame (used for audio uploads if the server accepts them).
    bool send_binary(const std::vector<uint8_t>& data, std::string& error);

private:
    struct Impl;

    int read_raw(uint8_t* buffer, std::size_t size, int timeout_ms, std::string& error);
    bool read_exact(uint8_t* buffer, std::size_t size, int timeout_ms, std::string& error);
    bool read_frame(std::string& payload, int& opcode, int timeout_ms, bool& timed_out,
                    std::string& error);
    bool write_bytes(const uint8_t* data, std::size_t size, std::string& error);
    bool send_frame(int opcode, const uint8_t* payload, std::size_t size, std::string& error);

    bool connected_{false};
    bool secure_{false};
    bool use_tls_{false};
    std::string host_;
    std::string port_;
    std::string path_;
    std::string rng_state_;
    Impl* impl_{nullptr};
};

} // namespace platform::net
