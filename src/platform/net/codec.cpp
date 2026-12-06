/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "codec.h"

#include <cctype>
#include <cstddef>

namespace platform::codec {
namespace {

constexpr char kBase64Alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int base64_value(char c) {
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

bool is_unreserved(unsigned char c) {
    return std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~';
}

} // namespace

std::string base64_encode(const uint8_t* data, std::size_t size) {
    std::string out;
    if (!data || size == 0) {
        return out;
    }
    out.reserve(((size + 2) / 3) * 4);

    std::size_t index = 0;
    while (index + 3 <= size) {
        const uint32_t chunk = (static_cast<uint32_t>(data[index]) << 16U) |
                               (static_cast<uint32_t>(data[index + 1]) << 8U) |
                               static_cast<uint32_t>(data[index + 2]);
        out.push_back(kBase64Alphabet[(chunk >> 18U) & 0x3FU]);
        out.push_back(kBase64Alphabet[(chunk >> 12U) & 0x3FU]);
        out.push_back(kBase64Alphabet[(chunk >> 6U) & 0x3FU]);
        out.push_back(kBase64Alphabet[chunk & 0x3FU]);
        index += 3;
    }

    const std::size_t remaining = size - index;
    if (remaining == 1) {
        const uint32_t chunk = static_cast<uint32_t>(data[index]) << 16U;
        out.push_back(kBase64Alphabet[(chunk >> 18U) & 0x3FU]);
        out.push_back(kBase64Alphabet[(chunk >> 12U) & 0x3FU]);
        out.push_back('=');
        out.push_back('=');
    }
    else if (remaining == 2) {
        const uint32_t chunk = (static_cast<uint32_t>(data[index]) << 16U) |
                               (static_cast<uint32_t>(data[index + 1]) << 8U);
        out.push_back(kBase64Alphabet[(chunk >> 18U) & 0x3FU]);
        out.push_back(kBase64Alphabet[(chunk >> 12U) & 0x3FU]);
        out.push_back(kBase64Alphabet[(chunk >> 6U) & 0x3FU]);
        out.push_back('=');
    }

    return out;
}

std::string base64_encode(const std::vector<uint8_t>& data) {
    return base64_encode(data.data(), data.size());
}

bool base64_decode(const std::string& text, std::vector<uint8_t>& out) {
    out.clear();
    uint32_t buffer = 0;
    int bits = 0;
    for (char raw : text) {
        if (raw == '=' || raw == '\n' || raw == '\r' || raw == ' ') {
            continue;
        }
        const int value = base64_value(raw);
        if (value < 0) {
            return false;
        }
        buffer = (buffer << 6U) | static_cast<uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((buffer >> bits) & 0xFFU));
        }
    }
    return true;
}

std::string url_encode(const std::string& input) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size());
    for (unsigned char c : input) {
        if (is_unreserved(c)) {
            out.push_back(static_cast<char>(c));
        }
        else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4U) & 0x0FU]);
            out.push_back(kHex[c & 0x0FU]);
        }
    }
    return out;
}

std::string data_url_mime(const std::string& data_url) {
    constexpr const char* kPrefix = "data:";
    if (data_url.rfind(kPrefix, 0) != 0) {
        return {};
    }
    const auto comma = data_url.find(',');
    if (comma == std::string::npos) {
        return {};
    }
    auto header = data_url.substr(5, comma - 5);
    const auto semicolon = header.find(';');
    if (semicolon != std::string::npos) {
        header = header.substr(0, semicolon);
    }
    return header;
}

std::string data_url_payload(const std::string& data_url) {
    const auto marker = data_url.find(";base64,");
    if (marker == std::string::npos) {
        return {};
    }
    return data_url.substr(marker + 8);
}

} // namespace platform::codec
