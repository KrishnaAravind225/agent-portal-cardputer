/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "websocket_client.h"

#include "codec.h"
#include "http_client.h"
#include "tcp_socket.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <random>

// WSS + accept-key SHA-1 require OpenSSL; enabled via APP_PLATFORM_HAS_TLS.
#if defined(APP_PLATFORM_HAS_TLS) && !defined(_WIN32)
#define WS_TLS 1
#include <openssl/sha.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#else
#define WS_TLS 0
#endif

namespace platform::net {
namespace {

constexpr const char* kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

constexpr int kOpContinuation = 0x0;
constexpr int kOpText = 0x1;
constexpr int kOpBinary = 0x2;
constexpr int kOpClose = 0x8;
constexpr int kOpPing = 0x9;
constexpr int kOpPong = 0xA;

std::string make_client_key() {
    std::random_device device;
    std::mt19937 generator(device());
    std::uniform_int_distribution<int> distribution(0, 255);
    uint8_t bytes[16]{};
    for (auto& byte : bytes) {
        byte = static_cast<uint8_t>(distribution(generator));
    }
    return codec::base64_encode(bytes, sizeof(bytes));
}

#if WS_TLS

std::string compute_accept_key(const std::string& client_key) {
    const std::string source = client_key + kGuid;
    uint8_t digest[SHA_DIGEST_LENGTH]{};
    SHA1(reinterpret_cast<const uint8_t*>(source.data()), source.size(), digest);
    return codec::base64_encode(digest, sizeof(digest));
}

#else

std::string compute_accept_key(const std::string& client_key) {
    // Without a SHA-1 backend the accept token is not validated; the upgrade
    // status line is still checked, which is sufficient for trusted servers.
    (void)client_key;
    return {};
}

#endif

std::string to_lower(std::string value) {
    for (auto& c : value) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return value;
}

} // namespace

#if WS_TLS
struct WebSocketClient::Impl {
    TcpSocket socket;
    SSL_CTX* ctx{nullptr};
    SSL* ssl{nullptr};

    ~Impl() { teardown(); }

    void teardown() {
        if (ssl) {
            SSL_shutdown(ssl);
            SSL_free(ssl);
            ssl = nullptr;
        }
        if (ctx) {
            SSL_CTX_free(ctx);
            ctx = nullptr;
        }
    }
};
#else
struct WebSocketClient::Impl {
    TcpSocket socket;
};
#endif

WebSocketClient::WebSocketClient() : impl_(new Impl()) {}

WebSocketClient::~WebSocketClient() {
    close();
    delete impl_;
    impl_ = nullptr;
}

bool WebSocketClient::connect(const std::string& url, int timeout_ms, std::string& error) {
    close();

    ParsedUrl parsed;
    std::string scheme_url = url;
    if (scheme_url.rfind("wss://", 0) == 0) {
        secure_ = true;
        scheme_url = "https://" + scheme_url.substr(6);
    }
    else if (scheme_url.rfind("ws://", 0) == 0) {
        secure_ = false;
        scheme_url = "http://" + scheme_url.substr(5);
    }
    else {
        error = "unsupported WebSocket URL scheme";
        return false;
    }

    if (!parse_url(scheme_url, parsed, error)) {
        return false;
    }
    host_ = parsed.host;
    port_ = parsed.port;
    path_ = parsed.query.empty() ? parsed.path : parsed.path + "?" + parsed.query;

    if (!impl_->socket.connect(host_, static_cast<uint16_t>(std::atoi(port_.c_str())),
                               timeout_ms, error)) {
        return false;
    }

#if WS_TLS
    if (secure_) {
        impl_->ctx = SSL_CTX_new(TLS_client_method());
        if (!impl_->ctx) {
            error = "failed to create TLS context";
            return false;
        }
        SSL_CTX_set_default_verify_paths(impl_->ctx);
        SSL_CTX_set_verify(impl_->ctx, SSL_VERIFY_PEER, nullptr);
        impl_->ssl = SSL_new(impl_->ctx);
        if (!impl_->ssl) {
            error = "failed to create TLS session";
            return false;
        }
        SSL_set_tlsext_host_name(impl_->ssl, host_.c_str());
        SSL_set1_host(impl_->ssl, host_.c_str());
        SSL_set_fd(impl_->ssl, static_cast<int>(impl_->socket.native_handle()));
        for (;;) {
            const int result = SSL_connect(impl_->ssl);
            if (result == 1) {
                break;
            }
            const int ssl_error = SSL_get_error(impl_->ssl, result);
            if (ssl_error == SSL_ERROR_WANT_READ) {
                impl_->socket.wait_for(false, timeout_ms);
                continue;
            }
            if (ssl_error == SSL_ERROR_WANT_WRITE) {
                impl_->socket.wait_for(true, timeout_ms);
                continue;
            }
            error = "TLS handshake failed";
            return false;
        }
        if (SSL_get_verify_result(impl_->ssl) != X509_V_OK) {
            error = "TLS certificate verification failed";
            return false;
        }
    }
#else
    if (secure_) {
        error = "wss:// is not supported on this build; use ws:// or run the agent on http://";
        return false;
    }
#endif

    const std::string client_key = make_client_key();
    const std::string port_suffix =
        (secure_ && port_ == "443") || (!secure_ && port_ == "80") ? std::string()
                                                                   : ":" + port_;
    std::string handshake;
    handshake += "GET " + path_ + " HTTP/1.1\r\n";
    handshake += "Host: " + host_ + port_suffix + "\r\n";
    handshake += "Upgrade: websocket\r\n";
    handshake += "Connection: Upgrade\r\n";
    handshake += "Sec-WebSocket-Key: " + client_key + "\r\n";
    handshake += "Sec-WebSocket-Version: 13\r\n";
    handshake += "User-Agent: CardputerZero-Agent/1.0\r\n";
    handshake += "\r\n";

    if (!write_bytes(reinterpret_cast<const uint8_t*>(handshake.data()), handshake.size(), error)) {
        return false;
    }

    // Read the handshake response headers.
    std::string response;
    uint8_t buffer[512];
    while (response.find("\r\n\r\n") == std::string::npos) {
        const int received = read_raw(buffer, sizeof(buffer), timeout_ms, error);
        if (received == -2) {
            continue;
        }
        if (received <= 0) {
            error = error.empty() ? "WebSocket handshake closed" : error;
            return false;
        }
        response.append(reinterpret_cast<char*>(buffer), static_cast<std::size_t>(received));
    }

    const auto status_end = response.find("\r\n");
    const std::string status_line = response.substr(0, status_end);
    if (status_line.find("101") == std::string::npos) {
        error = "WebSocket upgrade rejected: " + status_line;
        return false;
    }

#if WS_TLS
    // Validate the accept token when the server includes one.
    const std::string lower = to_lower(response);
    const auto accept_pos = lower.find("sec-websocket-accept:");
    if (accept_pos != std::string::npos) {
        auto value_start = accept_pos + std::strlen("sec-websocket-accept:");
        auto value_end = response.find("\r\n", value_start);
        std::string expected = response.substr(value_start, value_end - value_start);
        while (!expected.empty() && (expected.front() == ' ' || expected.front() == '\t')) {
            expected.erase(expected.begin());
        }
        while (!expected.empty() && (expected.back() == ' ' || expected.back() == '\t')) {
            expected.pop_back();
        }
        if (!expected.empty() && expected != compute_accept_key(client_key)) {
            error = "WebSocket accept key mismatch";
            return false;
        }
    }
#endif

    connected_ = true;
    return true;
}

void WebSocketClient::close() {
    if (connected_) {
        std::string ignored;
        send_frame(kOpClose, nullptr, 0, ignored);
        connected_ = false;
    }
    if (impl_) {
#if WS_TLS
        impl_->teardown();
#endif
        impl_->socket.close();
    }
}

int WebSocketClient::read_raw(uint8_t* buffer, std::size_t size, int timeout_ms, std::string& error) {
    if (!impl_) {
        error = "socket unavailable";
        return -1;
    }
#if WS_TLS
    if (impl_->ssl) {
        for (;;) {
            const int received = SSL_read(impl_->ssl, buffer, static_cast<int>(size));
            if (received > 0) {
                return received;
            }
            const int ssl_error = SSL_get_error(impl_->ssl, received);
            if (ssl_error == SSL_ERROR_ZERO_RETURN) {
                return 0;
            }
            if (ssl_error == SSL_ERROR_WANT_READ) {
                if (!impl_->socket.wait_for(false, timeout_ms)) {
                    return -2;
                }
                continue;
            }
            if (ssl_error == SSL_ERROR_WANT_WRITE) {
                if (!impl_->socket.wait_for(true, timeout_ms)) {
                    return -2;
                }
                continue;
            }
            error = "TLS read failed";
            return -1;
        }
    }
#endif
    return impl_->socket.read_some(buffer, size, timeout_ms, error);
}

bool WebSocketClient::read_exact(uint8_t* buffer, std::size_t size, int timeout_ms,
                                 std::string& error) {
    std::size_t received_total = 0;
    int idle_loops = 0;
    while (received_total < size) {
        const int received = read_raw(buffer + received_total, size - received_total, timeout_ms, error);
        if (received == -2) {
            if (++idle_loops > 100) {
                error = "WebSocket read timed out";
                return false;
            }
            continue;
        }
        if (received <= 0) {
            error = error.empty() ? "WebSocket closed" : error;
            return false;
        }
        idle_loops = 0;
        received_total += static_cast<std::size_t>(received);
    }
    return true;
}

bool WebSocketClient::write_bytes(const uint8_t* data, std::size_t size, std::string& error) {
    if (!impl_) {
        error = "socket unavailable";
        return false;
    }
#if WS_TLS
    if (impl_->ssl) {
        std::size_t sent = 0;
        while (sent < size) {
            const int chunk = SSL_write(impl_->ssl, data + sent, static_cast<int>(size - sent));
            if (chunk > 0) {
                sent += static_cast<std::size_t>(chunk);
                continue;
            }
            const int ssl_error = SSL_get_error(impl_->ssl, chunk);
            if (ssl_error == SSL_ERROR_WANT_WRITE) {
                impl_->socket.wait_for(true, 10000);
                continue;
            }
            if (ssl_error == SSL_ERROR_WANT_READ) {
                impl_->socket.wait_for(false, 10000);
                continue;
            }
            error = "TLS write failed";
            return false;
        }
        return true;
    }
#endif
    return impl_->socket.write_all(data, size, 10000, error);
}

bool WebSocketClient::send_frame(int opcode, const uint8_t* payload, std::size_t size,
                                 std::string& error) {
    std::vector<uint8_t> frame;
    frame.reserve(size + 14);
    frame.push_back(static_cast<uint8_t>(0x80U | static_cast<uint8_t>(opcode)));

    const bool masked = true; // clients must mask
    if (size < 126) {
        frame.push_back(static_cast<uint8_t>((masked ? 0x80U : 0U) | static_cast<uint8_t>(size)));
    }
    else if (size <= 0xFFFF) {
        frame.push_back(static_cast<uint8_t>((masked ? 0x80U : 0U) | 126U));
        frame.push_back(static_cast<uint8_t>((size >> 8U) & 0xFFU));
        frame.push_back(static_cast<uint8_t>(size & 0xFFU));
    }
    else {
        frame.push_back(static_cast<uint8_t>((masked ? 0x80U : 0U) | 127U));
        // RFC 6455: 64-bit extended payload length, network byte order
        // (most-significant byte first). shift 56 -> 0 emits big-endian.
        const uint64_t len = static_cast<uint64_t>(size);
        for (int shift = 56; shift >= 0; shift -= 8) {
            frame.push_back(static_cast<uint8_t>((len >> shift) & 0xFFU));
        }
    }

    if (masked) {
        uint8_t mask[4]{};
        std::random_device device;
        std::mt19937 generator(device());
        std::uniform_int_distribution<int> distribution(0, 255);
        for (auto& byte : mask) {
            byte = static_cast<uint8_t>(distribution(generator));
        }
        frame.insert(frame.end(), mask, mask + 4);
        const std::size_t header_size = frame.size();
        frame.resize(header_size + size);
        for (std::size_t i = 0; i < size; ++i) {
            frame[header_size + i] = payload[i] ^ mask[i % 4];
        }
    }
    else if (size > 0) {
        frame.insert(frame.end(), payload, payload + size);
    }

    return write_bytes(frame.data(), frame.size(), error);
}

bool WebSocketClient::read_frame(std::string& payload, int& opcode, int timeout_ms,
                                 bool& timed_out, std::string& error) {
    timed_out = false;
    payload.clear();

    int idle_loops = 0;
    bool assembling = false;

    for (;;) {
        uint8_t header[2]{};
        const int first = read_raw(header, 1, timeout_ms, error);
        if (first == -2) {
            if (++idle_loops > 20) {
                timed_out = true;
                return false;
            }
            continue;
        }
        if (first <= 0) {
            error = error.empty() ? "WebSocket closed" : error;
            return false;
        }
        if (!read_exact(header + 1, 1, timeout_ms, error)) {
            return false;
        }

        const bool fin = (header[0] & 0x80U) != 0;
        const int frame_opcode = header[0] & 0x0FU;
        const bool masked = (header[1] & 0x80U) != 0;
        uint64_t length = header[1] & 0x7FU;

        if (length == 126) {
            uint8_t extended[2]{};
            if (!read_exact(extended, 2, timeout_ms, error)) {
                return false;
            }
            length = (static_cast<uint64_t>(extended[0]) << 8U) | extended[1];
        }
        else if (length == 127) {
            uint8_t extended[8]{};
            if (!read_exact(extended, 8, timeout_ms, error)) {
                return false;
            }
            length = 0;
            for (uint8_t byte : extended) {
                length = (length << 8U) | byte;
            }
        }

        uint8_t mask[4]{};
        if (masked && !read_exact(mask, 4, timeout_ms, error)) {
            return false;
        }

        std::string data(static_cast<std::size_t>(length), '\0');
        if (length > 0 &&
            !read_exact(reinterpret_cast<uint8_t*>(&data[0]), static_cast<std::size_t>(length),
                        timeout_ms, error)) {
            return false;
        }
        if (masked) {
            for (std::size_t i = 0; i < data.size(); ++i) {
                data[i] = static_cast<char>(data[i] ^ mask[i % 4]);
            }
        }

        if (frame_opcode == kOpPing) {
            std::string pong_error;
            send_frame(kOpPong, reinterpret_cast<const uint8_t*>(data.data()), data.size(),
                       pong_error);
            continue;
        }
        if (frame_opcode == kOpPong) {
            continue;
        }
        if (frame_opcode == kOpClose) {
            error = "WebSocket closed by peer";
            return false;
        }

        // Payload accumulation across fragmented frames.
        if (frame_opcode == kOpContinuation) {
            payload += data;
        }
        else {
            if (assembling) {
                payload.clear();
            }
            payload = std::move(data);
            assembling = true;
            opcode = frame_opcode;
        }
        assembling = true;

        if (fin) {
            if (opcode != kOpText && opcode != kOpBinary) {
                payload.clear();
                opcode = kOpText;
            }
            return true;
        }
    }
}

bool WebSocketClient::receive_text(std::string& text, int timeout_ms, bool& timed_out,
                                   std::string& error) {
    text.clear();
    error.clear();

    for (int attempts = 0; attempts < 8; ++attempts) {
        if (!connected_) {
            error = "WebSocket not connected";
            return false;
        }
        std::string payload;
        int opcode = kOpText;
        if (!read_frame(payload, opcode, timeout_ms, timed_out, error)) {
            if (timed_out) {
                return false;
            }
            connected_ = false;
            return false;
        }
        if (opcode == kOpText) {
            text = std::move(payload);
            return true;
        }
        // Skip binary frames, keep waiting for text.
    }
    error = "no text frame received";
    return false;
}

bool WebSocketClient::send_text(const std::string& text, std::string& error) {
    if (!connected_) {
        error = "WebSocket not connected";
        return false;
    }
    return send_frame(kOpText, reinterpret_cast<const uint8_t*>(text.data()), text.size(), error);
}

bool WebSocketClient::send_binary(const std::vector<uint8_t>& data, std::string& error) {
    if (!connected_) {
        error = "WebSocket not connected";
        return false;
    }
    return send_frame(kOpBinary, data.data(), data.size(), error);
}

bool WebSocketClient::send_ping(std::string& error) {
    if (!connected_) {
        error = "WebSocket not connected";
        return false;
    }
    return send_frame(kOpPing, nullptr, 0, error);
}

} // namespace platform::net
