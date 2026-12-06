/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "tcp_socket.h"

#include <cerrno>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace platform::net {
namespace {

#if defined(_WIN32)
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;

void close_handle(SocketHandle handle) {
    if (handle != kInvalidSocket) {
        ::closesocket(handle);
    }
}

std::string last_error_text() {
    return std::string("socket error ") + std::to_string(::WSAGetLastError());
}

void configure_nonblocking(SocketHandle handle, bool enabled) {
    u_long mode = enabled ? 1UL : 0UL;
    ::ioctlsocket(handle, FIONBIO, &mode);
}
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;

void close_handle(SocketHandle handle) {
    if (handle != kInvalidSocket) {
        ::close(handle);
    }
}

std::string last_error_text() {
    return std::string(std::strerror(errno));
}

void configure_nonblocking(SocketHandle handle, bool enabled) {
    const int flags = ::fcntl(handle, F_GETFL, 0);
    if (flags < 0) {
        return;
    }
    ::fcntl(handle, F_SETFL, enabled ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK));
}
#endif

bool is_would_block() {
#if defined(_WIN32)
    return ::WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS;
#endif
}

// Waits for readability/writability using select() for portability.
// Returns 1 ready, 0 timeout, -1 error.
int wait_ready(SocketHandle handle, bool for_write, int timeout_ms) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(handle, &set);

    timeval timeout{};
    timeout.tv_sec = timeout_ms / 1000;
    timeout.tv_usec = (timeout_ms % 1000) * 1000;

#if defined(_WIN32)
    const int result = ::select(0, for_write ? nullptr : &set, for_write ? &set : nullptr,
                                nullptr, &timeout);
#else
    const int result = ::select(handle + 1,
                                for_write ? nullptr : &set,
                                for_write ? &set : nullptr,
                                nullptr,
                                &timeout);
#endif
    if (result < 0) {
        return -1;
    }
    return result == 0 ? 0 : 1;
}

} // namespace

bool global_init(std::string& error) {
#if defined(_WIN32)
    static bool initialized = false;
    if (initialized) {
        return true;
    }
    WSADATA data{};
    const int result = ::WSAStartup(MAKEWORD(2, 2), &data);
    if (result != 0) {
        error = "WSAStartup failed: " + std::to_string(result);
        return false;
    }
    initialized = true;
#else
    static bool initialized = true;
    if (!initialized) {
        error = "networking unavailable";
        return false;
    }
#endif
    return true;
}

bool resolve(const std::string& host, std::string& error) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* result = nullptr;
    const int rc = ::getaddrinfo(host.c_str(), nullptr, &hints, &result);
    if (rc != 0 || !result) {
#if defined(_WIN32)
        error = "resolve failed for " + host + " (" + std::to_string(rc) + ")";
#else
        error = "resolve failed for " + host + ": " + ::gai_strerror(rc);
#endif
        return false;
    }
    ::freeaddrinfo(result);
    return true;
}

TcpSocket::TcpSocket() = default;

TcpSocket::~TcpSocket() {
    close();
}

bool TcpSocket::connect(const std::string& host, uint16_t port, int deadline_ms, std::string& error) {
    close();

    if (!global_init(error)) {
        return false;
    }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* candidates = nullptr;
    const std::string port_text = std::to_string(port);
    const int rc = ::getaddrinfo(host.c_str(), port_text.c_str(), &hints, &candidates);
    if (rc != 0 || !candidates) {
#if defined(_WIN32)
        error = "resolve failed for " + host + " (" + std::to_string(rc) + ")";
#else
        error = "resolve failed for " + host + ": " + ::gai_strerror(rc);
#endif
        return false;
    }

    std::string last_error = "connection failed";
    for (addrinfo* candidate = candidates; candidate != nullptr; candidate = candidate->ai_next) {
        const auto handle = ::socket(candidate->ai_family, candidate->ai_socktype, candidate->ai_protocol);
        if (handle == kInvalidSocket) {
            last_error = last_error_text();
            continue;
        }

        configure_nonblocking(handle, true);
        const int result = ::connect(handle,
                                     candidate->ai_addr,
                                     static_cast<int>(candidate->ai_addrlen));
        if (result == 0) {
            handle_ = static_cast<std::intptr_t>(handle);
            handle_valid_ = true;
            break;
        }

        if (!is_would_block()) {
            last_error = last_error_text();
            close_handle(handle);
            continue;
        }

        const int ready = wait_ready(handle, true, deadline_ms);
        if (ready <= 0) {
            last_error = ready == 0 ? "connect timed out" : last_error_text();
            close_handle(handle);
            continue;
        }

        int socket_error = 0;
#if defined(_WIN32)
        int length = sizeof(socket_error);
#else
        socklen_t length = sizeof(socket_error);
#endif
        ::getsockopt(handle, SOL_SOCKET, SO_ERROR,
                     reinterpret_cast<char*>(&socket_error), &length);
        if (socket_error != 0) {
#if defined(_WIN32)
            last_error = "connect failed: " + std::to_string(socket_error);
#else
            last_error = std::string("connect failed: ") + std::strerror(socket_error);
#endif
            close_handle(handle);
            continue;
        }

        configure_nonblocking(handle, true);
        handle_ = static_cast<std::intptr_t>(handle);
        handle_valid_ = true;
        break;
    }

    ::freeaddrinfo(candidates);

    if (!handle_valid_) {
        error = last_error;
        return false;
    }

    set_no_delay(true);
    return true;
}

void TcpSocket::set_no_delay(bool enabled) {
    if (!handle_valid_) {
        return;
    }
    const int flag = enabled ? 1 : 0;
    ::setsockopt(static_cast<SocketHandle>(handle_), IPPROTO_TCP, TCP_NODELAY,
                 reinterpret_cast<const char*>(&flag), sizeof(flag));
}

int TcpSocket::read_some(void* buffer, std::size_t size, int timeout_ms, std::string& error) {
    if (!handle_valid_) {
        error = "socket not connected";
        return -1;
    }
    const auto handle = static_cast<SocketHandle>(handle_);

    const int ready = wait_ready(handle, false, timeout_ms);
    if (ready == 0) {
        return -2;
    }
    if (ready < 0) {
        error = last_error_text();
        return -1;
    }

#if defined(_WIN32)
    const int received = ::recv(handle, static_cast<char*>(buffer), static_cast<int>(size), 0);
#else
    const auto received = ::recv(handle, buffer, size, 0);
#endif
    if (received == 0) {
        return 0;
    }
    if (received < 0) {
        if (is_would_block()) {
            return -2;
        }
        error = last_error_text();
        return -1;
    }
    return received;
}

bool TcpSocket::write_all(const void* data, std::size_t size, int timeout_ms, std::string& error) {
    if (!handle_valid_) {
        error = "socket not connected";
        return false;
    }
    const auto handle = static_cast<SocketHandle>(handle_);
    const auto* bytes = static_cast<const uint8_t*>(data);
    std::size_t sent = 0;

    while (sent < size) {
        const int ready = wait_ready(handle, true, timeout_ms);
        if (ready == 0) {
            error = "write timed out";
            return false;
        }
        if (ready < 0) {
            error = last_error_text();
            return false;
        }

#if defined(_WIN32)
        const int chunk = ::send(handle,
                                 reinterpret_cast<const char*>(bytes + sent),
                                 static_cast<int>(size - sent),
                                 0);
#else
        const auto chunk = ::send(handle, bytes + sent, size - sent, MSG_NOSIGNAL);
#endif
        if (chunk < 0) {
            if (is_would_block()) {
                continue;
            }
            error = last_error_text();
            return false;
        }
        sent += static_cast<std::size_t>(chunk);
        // Non-blocking sockets may accept a partial write; loop until done.
    }
    return true;
}

bool TcpSocket::wait_for(bool for_write, int timeout_ms) {
    if (!handle_valid_) {
        return false;
    }
    return wait_ready(static_cast<SocketHandle>(handle_), for_write, timeout_ms) > 0;
}

bool TcpSocket::write_all(const std::string& data, int timeout_ms, std::string& error) {
    return write_all(data.data(), data.size(), timeout_ms, error);
}

void TcpSocket::close() {
    if (handle_valid_) {
        close_handle(static_cast<SocketHandle>(handle_));
        handle_ = -1;
        handle_valid_ = false;
    }
}

} // namespace platform::net
