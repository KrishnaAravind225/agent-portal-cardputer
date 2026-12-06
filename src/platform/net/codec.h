/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform::codec {

// Standard base64 with '=' padding (RFC 4648).
std::string base64_encode(const uint8_t* data, std::size_t size);
std::string base64_encode(const std::vector<uint8_t>& data);
bool base64_decode(const std::string& text, std::vector<uint8_t>& out);

// Percent-encoding for query strings (RFC 3986 unreserved set kept as-is).
std::string url_encode(const std::string& input);

// Extracts the payload of a `data:<mime>;base64,<data>` URL.
// Returns an empty string when the input is not a base64 data URL.
std::string data_url_payload(const std::string& data_url);

// Returns the mime type of a `data:<mime>;base64,` URL, or "" when absent.
std::string data_url_mime(const std::string& data_url);

} // namespace platform::codec
