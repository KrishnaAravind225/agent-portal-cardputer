/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "http_client.h"

#include "tcp_socket.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#elif defined(APP_PLATFORM_HAS_TLS)

#include <openssl/err.h>
#include <openssl/ssl.h>

#endif

namespace platform::net {
namespace {

std::string to_lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

std::string trim(std::string value) {
    const auto not_space = [](unsigned char c) { return std::isspace(c) == 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    return value;
}

#if !defined(_WIN32)

// Decodes a `Transfer-Encoding: chunked` body. Falls back to the raw text when
// the framing is malformed so callers can still inspect the error page.
std::string decode_chunked(const std::string& raw) {
    std::string out;
    std::size_t position = 0;
    while (position < raw.size()) {
        const auto line_end = raw.find("\r\n", position);
        if (line_end == std::string::npos) {
            break;
        }
        const auto size_text = raw.substr(position, line_end - position);
        char* end_ptr = nullptr;
        const auto chunk_size = std::strtoul(size_text.c_str(), &end_ptr, 16);
        if (end_ptr == size_text.c_str()) {
            return raw;
        }
        position = line_end + 2;
        if (chunk_size == 0) {
            break;
        }
        if (position + chunk_size > raw.size()) {
            out.append(raw, position, std::string::npos);
            break;
        }
        out.append(raw, position, chunk_size);
        position += chunk_size + 2; // skip payload and trailing CRLF
    }
    return out;
}

std::string build_request(const ParsedUrl& url,
                          const std::string& request_target,
                          const std::string& method,
                          const std::string& body,
                          const std::string& content_type,
                          const std::string& bearer_token) {
    std::string request;
    request += method + " " + request_target + " HTTP/1.1\r\n";
    const std::string port_suffix =
        (url.secure && url.port == "443") || (!url.secure && url.port == "80")
            ? std::string()
            : ":" + url.port;
    request += "Host: " + url.host + port_suffix + "\r\n";
    request += "Accept: application/json\r\n";
    request += "User-Agent: CardputerZero-Agent/1.0\r\n";
    request += "Connection: close\r\n";
    if (!bearer_token.empty()) {
        request += "Authorization: Bearer " + bearer_token + "\r\n";
    }
    if (!body.empty()) {
        request += "Content-Type: " + content_type + "\r\n";
        request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    }
    request += "\r\n";
    if (!body.empty()) {
        request += body;
    }
    return request;
}

class TlsSession {
public:
    ~TlsSession() { close(); }

    bool open(TcpSocket& socket, bool secure, const std::string& host, std::string& error) {
        socket_ = &socket;
        if (!secure) {
            return true;
        }
#if !defined(APP_PLATFORM_HAS_TLS)
        error = "HTTPS is not available in this build (configure with TLS enabled)";
        return false;
#else
        (void)host;
        ctx_ = SSL_CTX_new(TLS_client_method());
        if (!ctx_) {
            error = "failed to create TLS context";
            return false;
        }
        SSL_CTX_set_default_verify_paths(ctx_);
        SSL_CTX_set_verify(ctx_, SSL_VERIFY_PEER, nullptr);

        ssl_ = SSL_new(ctx_);
        if (!ssl_) {
            error = "failed to create TLS session";
            return false;
        }

        SSL_set_tlsext_host_name(ssl_, host.c_str());
        SSL_set1_host(ssl_, host.c_str());
        const int fd = static_cast<int>(socket.native_handle());
        SSL_set_fd(ssl_, fd);
        if (!handshake(socket, error)) {
            return false;
        }
        if (SSL_get_verify_result(ssl_) != X509_V_OK) {
            error = "TLS certificate verification failed";
            return false;
        }
        return true;
#endif
    }

#if defined(APP_PLATFORM_HAS_TLS)
    bool handshake(TcpSocket& socket, std::string& error) {
        for (;;) {
            const int result = SSL_connect(ssl_);
            if (result == 1) {
                return true;
            }
            const int ssl_error = SSL_get_error(ssl_, result);
            if (ssl_error == SSL_ERROR_WANT_READ) {
                socket.wait_for(false, 10000);
                continue;
            }
            if (ssl_error == SSL_ERROR_WANT_WRITE) {
                socket.wait_for(true, 10000);
                continue;
            }
            error = "TLS handshake failed";
            return false;
        }
    }
#endif

    int read_some(void* buffer, std::size_t size, int timeout_ms, std::string& error) {
#if defined(APP_PLATFORM_HAS_TLS)
        if (ssl_) {
            for (;;) {
                const int received = SSL_read(ssl_, buffer, static_cast<int>(size));
                if (received > 0) {
                    return received;
                }
                const int ssl_error = SSL_get_error(ssl_, received);
                if (ssl_error == SSL_ERROR_ZERO_RETURN) {
                    return 0;
                }
                if (ssl_error == SSL_ERROR_WANT_READ) {
                    if (!socket_->wait_for(false, timeout_ms)) {
                        return -2;
                    }
                    continue;
                }
                if (ssl_error == SSL_ERROR_WANT_WRITE) {
                    if (!socket_->wait_for(true, timeout_ms)) {
                        return -2;
                    }
                    continue;
                }
                error = "TLS read failed";
                return -1;
            }
        }
#endif
        return socket_->read_some(buffer, size, timeout_ms, error);
    }

    bool write_all(const std::string& data, std::string& error) {
#if defined(APP_PLATFORM_HAS_TLS)
        if (ssl_) {
            std::size_t sent = 0;
            while (sent < data.size()) {
                const int chunk = SSL_write(ssl_, data.data() + sent,
                                            static_cast<int>(data.size() - sent));
                if (chunk > 0) {
                    sent += static_cast<std::size_t>(chunk);
                    continue;
                }
                const int ssl_error = SSL_get_error(ssl_, chunk);
                if (ssl_error == SSL_ERROR_WANT_WRITE) {
                    socket_->wait_for(true, 10000);
                    continue;
                }
                if (ssl_error == SSL_ERROR_WANT_READ) {
                    socket_->wait_for(false, 10000);
                    continue;
                }
                error = "TLS write failed";
                return false;
            }
            return true;
        }
#endif
        return socket_->write_all(data, 10000, error);
    }

    void close() {
#if defined(APP_PLATFORM_HAS_TLS)
        if (ssl_) {
            SSL_shutdown(ssl_);
            SSL_free(ssl_);
            ssl_ = nullptr;
        }
        if (ctx_) {
            SSL_CTX_free(ctx_);
            ctx_ = nullptr;
        }
#endif
    }

private:
    TcpSocket* socket_{nullptr};
#if defined(APP_PLATFORM_HAS_TLS)
    SSL_CTX* ctx_{nullptr};
    SSL* ssl_{nullptr};
#endif
};

HttpResponse read_response(TlsSession& session) {
    HttpResponse response;
    std::string raw;
    char buffer[4096];

    std::size_t header_end = std::string::npos;
    std::string error;
    int timeout_loops = 50; // ~10 s at the 200 ms read timeout
    while (header_end == std::string::npos && timeout_loops-- > 0) {
        const int received = session.read_some(buffer, sizeof(buffer), 200, error);
        if (received == -2) {
            continue;
        }
        if (received <= 0) {
            if (received == 0) {
                break;
            }
            response.error = error.empty() ? "connection closed" : error;
            return response;
        }
        raw.append(buffer, static_cast<std::size_t>(received));
        header_end = raw.find("\r\n\r\n");
    }

    if (header_end == std::string::npos) {
        response.error = "incomplete HTTP response";
        return response;
    }

    const std::string head = raw.substr(0, header_end);
    std::string body = raw.substr(header_end + 4);

    // Status line.
    const auto line_end = head.find("\r\n");
    const std::string status_line = head.substr(0, line_end);
    const auto first_space = status_line.find(' ');
    if (first_space == std::string::npos) {
        response.error = "invalid HTTP status line";
        return response;
    }
    response.status_code = std::atoi(status_line.c_str() + first_space + 1);

    // Header map (lower-cased keys).
    std::size_t content_length = std::string::npos;
    bool chunked = false;
    std::size_t line_start = line_end == std::string::npos ? head.size() : line_end + 2;
    while (line_start < head.size()) {
        auto next = head.find("\r\n", line_start);
        if (next == std::string::npos) {
            next = head.size();
        }
        const std::string header = head.substr(line_start, next - line_start);
        const auto colon = header.find(':');
        if (colon != std::string::npos) {
            const std::string key = to_lower(trim(header.substr(0, colon)));
            const std::string value = trim(header.substr(colon + 1));
            if (key == "content-length") {
                content_length = static_cast<std::size_t>(std::strtoul(value.c_str(), nullptr, 10));
            }
            else if (key == "transfer-encoding" && to_lower(value).find("chunked") != std::string::npos) {
                chunked = true;
            }
        }
        line_start = next + 2;
    }

    if (content_length != std::string::npos) {
        while (body.size() < content_length) {
            const int received = session.read_some(buffer, sizeof(buffer), 200, error);
            if (received == -2) {
                continue;
            }
            if (received <= 0) {
                break;
            }
            body.append(buffer, static_cast<std::size_t>(received));
        }
        if (body.size() > content_length) {
            body.resize(content_length);
        }
    }
    else if (!chunked) {
        while (true) {
            const int received = session.read_some(buffer, sizeof(buffer), 200, error);
            if (received == -2) {
                continue;
            }
            if (received <= 0) {
                break;
            }
            body.append(buffer, static_cast<std::size_t>(received));
        }
    }
    else {
        // Chunked with Connection: close. `body` already holds the first chunk
        // bytes that arrived alongside the headers, so read the rest then decode
        // the combined buffer.
        while (true) {
            const int received = session.read_some(buffer, sizeof(buffer), 200, error);
            if (received == -2) {
                continue;
            }
            if (received <= 0) {
                break;
            }
            body.append(buffer, static_cast<std::size_t>(received));
        }
        body = decode_chunked(body);
    }

    response.body = std::move(body);
    response.success = true;
    return response;
}

#endif // !_WIN32

} // namespace

bool parse_url(const std::string& url, ParsedUrl& out, std::string& error) {
    out = ParsedUrl{};
    std::string rest;
    if (url.rfind("https://", 0) == 0) {
        out.secure = true;
        rest = url.substr(8);
    }
    else if (url.rfind("http://", 0) == 0) {
        out.secure = false;
        rest = url.substr(7);
    }
    else {
        error = "unsupported URL scheme: " + url;
        return false;
    }

    const auto slash = rest.find('/');
    const std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    const std::string path_query = slash == std::string::npos ? "/" : rest.substr(slash);

    const auto colon = authority.rfind(':');
    if (colon != std::string::npos) {
        out.host = authority.substr(0, colon);
        out.port = authority.substr(colon + 1);
    }
    else {
        out.host = authority;
        out.port = out.secure ? "443" : "80";
    }

    const auto question = path_query.find('?');
    if (question == std::string::npos) {
        out.path = path_query;
        out.query.clear();
    }
    else {
        out.path = path_query.substr(0, question);
        out.query = path_query.substr(question + 1);
    }
    if (out.host.empty()) {
        error = "URL has no host: " + url;
        return false;
    }
    return true;
}

HttpResponse http_request(const std::string& method,
                          const std::string& url,
                          const std::string& body,
                          const std::string& content_type,
                          const std::string& bearer_token,
                          int timeout_ms) {
    HttpResponse response;

    ParsedUrl parsed;
    std::string error;
    if (!parse_url(url, parsed, error)) {
        response.error = error;
        return response;
    }

#if defined(_WIN32)

    (void)timeout_ms;
    const std::string scheme = parsed.secure ? "https" : "http";
    std::wstring wide_scheme(scheme.begin(), scheme.end());
    std::wstring wide_host(parsed.host.begin(), parsed.host.end());
    std::wstring wide_path(parsed.path.begin(), parsed.path.end());
    if (!parsed.query.empty()) {
        wide_path += std::wstring(L"?") + std::wstring(parsed.query.begin(), parsed.query.end());
    }
    const std::wstring wide_method(method.begin(), method.end());
    const std::wstring wide_type(content_type.begin(), content_type.end());
    const std::wstring wide_token(bearer_token.begin(), bearer_token.end());

    HINTERNET session = WinHttpOpen(L"CardputerZero-Agent/1.0",
                                    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS,
                                    0);
    if (!session) {
        response.error = "WinHttpOpen failed";
        return response;
    }

    const INTERNET_PORT port = static_cast<INTERNET_PORT>(std::atoi(parsed.port.c_str()));
    HINTERNET connection = WinHttpConnect(session, wide_host.c_str(), port, 0);
    if (!connection) {
        response.error = "WinHttpConnect failed";
        WinHttpCloseHandle(session);
        return response;
    }

    const DWORD flags = parsed.secure ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET request = WinHttpOpenRequest(connection,
                                           wide_method.c_str(),
                                           wide_path.c_str(),
                                           nullptr,
                                           WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           flags);
    if (!request) {
        response.error = "WinHttpOpenRequest failed";
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return response;
    }

    std::wstring headers;
    if (!bearer_token.empty()) {
        headers += L"Authorization: Bearer " + wide_token + L"\r\n";
    }
    if (!body.empty()) {
        headers += L"Content-Type: " + wide_type + L"\r\n";
    }

    BOOL sent = WinHttpSendRequest(request,
                                   headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                   headers.empty() ? 0 : static_cast<DWORD>(-1L),
                                   body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
                                   static_cast<DWORD>(body.size()),
                                   static_cast<DWORD>(body.size()),
                                   0);

    if (sent) {
        sent = WinHttpReceiveResponse(request, nullptr);
    }

    if (!sent) {
        response.error = "HTTP send failed";
    }
    else {
        DWORD status = 0;
        DWORD status_size = sizeof(status);
        WinHttpQueryHeaders(request,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &status,
                            &status_size,
                            WINHTTP_NO_HEADER_INDEX);
        response.status_code = static_cast<int>(status);

        std::string collected;
        DWORD available = 0;
        do {
            available = 0;
            if (!WinHttpQueryDataAvailable(request, &available)) {
                break;
            }
            if (available == 0) {
                break;
            }
            std::string chunk(available, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(request, chunk.data(), available, &read)) {
                break;
            }
            collected.append(chunk.data(), read);
        } while (available > 0);

        response.body = std::move(collected);
        response.success = true;
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return response;

#else

    TcpSocket socket;
    if (!socket.connect(parsed.host, static_cast<uint16_t>(std::atoi(parsed.port.c_str())),
                        timeout_ms, error)) {
        response.error = error;
        return response;
    }

    TlsSession tls;
    if (!tls.open(socket, parsed.secure, parsed.host, error)) {
        response.error = error;
        return response;
    }

    const std::string target = parsed.query.empty() ? parsed.path
                                                    : parsed.path + "?" + parsed.query;
    const std::string request =
        build_request(parsed, target, method, body, content_type, bearer_token);

    if (!tls.write_all(request, error)) {
        response.error = error;
        return response;
    }

    return read_response(tls);

#endif
}

} // namespace platform::net
