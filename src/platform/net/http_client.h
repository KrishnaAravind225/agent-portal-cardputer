/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <string>

namespace platform::net {

struct HttpResponse {
    bool success{false};
    int status_code{0};
    std::string body;
    std::string error;

    bool ok() const { return success && status_code >= 200 && status_code < 300; }
};

// Sends a single HTTPS/HTTP request. Supports http:// and https:// URLs on the
// ports given by the URL (default 443/80). `body` may be empty for GET.
// `content_type` is only sent when `body` is non-empty.
HttpResponse http_request(const std::string& method,
                          const std::string& url,
                          const std::string& body,
                          const std::string& content_type,
                          const std::string& bearer_token,
                          int timeout_ms);

// Splits a URL into its parts. Returns false for unsupported schemes.
struct ParsedUrl {
    bool secure{true};
    std::string host;
    std::string port;
    std::string path;      // starts with '/'
    std::string query;     // without leading '?'
};
bool parse_url(const std::string& url, ParsedUrl& out, std::string& error);

} // namespace platform::net
