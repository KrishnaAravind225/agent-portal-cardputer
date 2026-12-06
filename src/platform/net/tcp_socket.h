/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace platform::net {

// Returns true once the platform networking stack is usable. Safe to call
// repeatedly; the first successful call keeps the stack initialized.
bool global_init(std::string& error);

// Blocking TCP connection with a connect timeout in milliseconds.
class TcpSocket {
public:
    TcpSocket();
    ~TcpSocket();

    TcpSocket(const TcpSocket&) = delete;
    TcpSocket& operator=(const TcpSocket&) = delete;

    // Resolves `host` and connects to `port`. Returns false and fills `error`
    // on failure. `deadline_ms` bounds the whole resolution/connect attempt.
    bool connect(const std::string& host, uint16_t port, int deadline_ms, std::string& error);

    bool connected() const { return handle_valid_; }

    // Reads up to `size` bytes. Returns >0 on data, 0 on a clean close,
    // -1 on error and -2 on timeout.
    int read_some(void* buffer, std::size_t size, int timeout_ms, std::string& error);

    // Waits until the socket is readable/writable or the timeout elapses.
    // Returns true when ready, false on timeout.
    bool wait_for(bool for_write, int timeout_ms);

    bool write_all(const void* data, std::size_t size, int timeout_ms, std::string& error);

    // Sends everything without blocking indefinitely (used for TLS handshakes).
    bool write_all(const std::string& data, int timeout_ms, std::string& error);

    void close();

    // Disables Nagle so small interactive frames go out promptly.
    void set_no_delay(bool enabled);

    // Underlying OS handle, exposed for TLS libraries.
    std::intptr_t native_handle() const { return handle_; }

private:
    std::intptr_t handle_{-1};
    bool handle_valid_{false};
};

// Resolves and returns the numeric IPv4/IPv6 addresses for a host name.
bool resolve(const std::string& host, std::string& error);

} // namespace platform::net
