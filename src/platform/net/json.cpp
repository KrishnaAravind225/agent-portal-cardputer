/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "json.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace platform::json {
namespace {

class Parser {
public:
    explicit Parser(const std::string& text) : text_(text) {}

    bool parse(Value& out, std::string& error) {
        skip_whitespace();
        if (!parse_value(out)) {
            error = error_.empty() ? "invalid JSON" : error_;
            return false;
        }
        skip_whitespace();
        if (position_ != text_.size()) {
            error = "trailing characters at offset " + std::to_string(position_);
            return false;
        }
        return true;
    }

private:
    bool parse_value(Value& out) {
        skip_whitespace();
        if (position_ >= text_.size()) {
            return fail("unexpected end of input");
        }

        switch (text_[position_]) {
            case 'n':
                return parse_literal("null", Value(nullptr), out);
            case 't':
                return parse_literal("true", Value(true), out);
            case 'f':
                return parse_literal("false", Value(false), out);
            case '"': {
                std::string value;
                if (!parse_string(value)) {
                    return false;
                }
                out = Value(std::move(value));
                return true;
            }
            case '[':
                return parse_array(out);
            case '{':
                return parse_object(out);
            default:
                return parse_number(out);
        }
    }

    bool parse_literal(const char* literal, Value value, Value& out) {
        const std::size_t length = std::strlen(literal);
        if (text_.compare(position_, length, literal) != 0) {
            return fail("invalid literal");
        }
        position_ += length;
        out = std::move(value);
        return true;
    }

    bool parse_number(Value& out) {
        const std::size_t start = position_;
        if (position_ < text_.size() && (text_[position_] == '-' || text_[position_] == '+')) {
            ++position_;
        }
        bool saw_digit = false;
        while (position_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[position_]))) {
            ++position_;
            saw_digit = true;
        }
        if (position_ < text_.size() && text_[position_] == '.') {
            ++position_;
            while (position_ < text_.size() &&
                   std::isdigit(static_cast<unsigned char>(text_[position_]))) {
                ++position_;
                saw_digit = true;
            }
        }
        if (saw_digit && position_ < text_.size() &&
            (text_[position_] == 'e' || text_[position_] == 'E')) {
            ++position_;
            if (position_ < text_.size() &&
                (text_[position_] == '-' || text_[position_] == '+')) {
                ++position_;
            }
            while (position_ < text_.size() &&
                   std::isdigit(static_cast<unsigned char>(text_[position_]))) {
                ++position_;
            }
        }

        if (!saw_digit) {
            return fail("invalid number");
        }

        const std::string token = text_.substr(start, position_ - start);
        out = Value(std::strtod(token.c_str(), nullptr));
        return true;
    }

    bool parse_string(std::string& out) {
        if (position_ >= text_.size() || text_[position_] != '"') {
            return fail("expected string");
        }
        ++position_;
        out.clear();

        while (position_ < text_.size()) {
            const char c = text_[position_++];
            if (c == '"') {
                return true;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (position_ >= text_.size()) {
                return fail("unterminated escape");
            }
            const char escape = text_[position_++];
            switch (escape) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t code_point = 0;
                    if (!parse_hex4(code_point)) {
                        return false;
                    }
                    // Handle surrogate pairs.
                    if (code_point >= 0xD800 && code_point <= 0xDBFF && position_ + 1 < text_.size() &&
                        text_[position_] == '\\' && text_[position_ + 1] == 'u') {
                        const std::size_t saved = position_;
                        position_ += 2;
                        uint32_t low = 0;
                        if (parse_hex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                            code_point = 0x10000 +
                                         ((code_point - 0xD800) << 10) +
                                         (low - 0xDC00);
                        }
                        else {
                            position_ = saved;
                        }
                    }
                    append_utf8(code_point, out);
                    break;
                }
                default:
                    return fail("invalid escape");
            }
        }
        return fail("unterminated string");
    }

    bool parse_hex4(uint32_t& out) {
        if (position_ + 4 > text_.size()) {
            return fail("truncated unicode escape");
        }
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[position_++];
            out <<= 4U;
            if (c >= '0' && c <= '9') {
                out |= static_cast<uint32_t>(c - '0');
            }
            else if (c >= 'a' && c <= 'f') {
                out |= static_cast<uint32_t>(c - 'a' + 10);
            }
            else if (c >= 'A' && c <= 'F') {
                out |= static_cast<uint32_t>(c - 'A' + 10);
            }
            else {
                return fail("invalid hex digit");
            }
        }
        return true;
    }

    static void append_utf8(uint32_t code_point, std::string& out) {
        if (code_point < 0x80) {
            out.push_back(static_cast<char>(code_point));
        }
        else if (code_point < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code_point >> 6)));
            out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
        }
        else if (code_point < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (code_point >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
        }
        else {
            out.push_back(static_cast<char>(0xF0 | (code_point >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
        }
    }

    bool parse_array(Value& out) {
        ++position_; // '['
        Value::Array items;
        skip_whitespace();
        if (position_ < text_.size() && text_[position_] == ']') {
            ++position_;
            out = Value(std::move(items));
            return true;
        }
        while (true) {
            Value item;
            if (!parse_value(item)) {
                return false;
            }
            items.push_back(std::move(item));
            skip_whitespace();
            if (position_ >= text_.size()) {
                return fail("unterminated array");
            }
            const char c = text_[position_++];
            if (c == ']') {
                break;
            }
            if (c != ',') {
                return fail("expected ',' or ']' in array");
            }
        }
        out = Value(std::move(items));
        return true;
    }

    bool parse_object(Value& out) {
        ++position_; // '{'
        Value::Object members;
        skip_whitespace();
        if (position_ < text_.size() && text_[position_] == '}') {
            ++position_;
            out = Value(std::move(members));
            return true;
        }
        while (true) {
            skip_whitespace();
            std::string key;
            if (!parse_string(key)) {
                return false;
            }
            skip_whitespace();
            if (position_ >= text_.size() || text_[position_] != ':') {
                return fail("expected ':' in object");
            }
            ++position_;
            Value member;
            if (!parse_value(member)) {
                return false;
            }
            members.emplace_back(std::move(key), std::move(member));
            skip_whitespace();
            if (position_ >= text_.size()) {
                return fail("unterminated object");
            }
            const char c = text_[position_++];
            if (c == '}') {
                break;
            }
            if (c != ',') {
                return fail("expected ',' or '}' in object");
            }
        }
        out = Value(std::move(members));
        return true;
    }

    void skip_whitespace() {
        while (position_ < text_.size() &&
               std::isspace(static_cast<unsigned char>(text_[position_]))) {
            ++position_;
        }
    }

    bool fail(const char* message) {
        if (error_.empty()) {
            error_ = std::string(message) + " at offset " + std::to_string(position_);
        }
        return false;
    }

    const std::string& text_;
    std::size_t position_{0};
    std::string error_;
};

void dump_string(const std::string& input, std::string& out) {
    out.push_back('"');
    for (char raw : input) {
        const auto c = static_cast<unsigned char>(raw);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20U) {
                    char buffer[8]{};
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                    out += buffer;
                }
                else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

} // namespace

Value::Value() = default;
Value::Value(std::nullptr_t) : type_(Type::Null) {}
Value::Value(bool value) : type_(Type::Bool), bool_(value) {}
Value::Value(int value) : type_(Type::Number), number_(static_cast<double>(value)) {}
Value::Value(int64_t value) : type_(Type::Number), number_(static_cast<double>(value)) {}
Value::Value(double value) : type_(Type::Number), number_(value) {}
Value::Value(const char* value) : type_(Type::String), string_(value ? value : "") {}
Value::Value(std::string value) : type_(Type::String), string_(std::move(value)) {}
Value::Value(Array array) : type_(Type::Array), array_(std::move(array)) {}
Value::Value(Object object) : type_(Type::Object), object_(std::move(object)) {}

bool Value::bool_value(bool fallback) const {
    if (type_ == Type::Bool) {
        return bool_;
    }
    if (type_ == Type::Number) {
        return number_ != 0.0;
    }
    return fallback;
}

int64_t Value::int_value(int64_t fallback) const {
    if (type_ == Type::Number) {
        return static_cast<int64_t>(number_);
    }
    if (type_ == Type::Bool) {
        return bool_ ? 1 : 0;
    }
    return fallback;
}

double Value::double_value(double fallback) const {
    if (type_ == Type::Number) {
        return number_;
    }
    return fallback;
}

const std::string& Value::string_value() const {
    static const std::string empty;
    return type_ == Type::String ? string_ : empty;
}

std::string Value::string_value(const std::string& fallback) const {
    return type_ == Type::String ? string_ : fallback;
}

bool Value::has(const std::string& key) const {
    return find(key) != nullptr;
}

const Value* Value::find(const std::string& key) const {
    if (type_ != Type::Object) {
        return nullptr;
    }
    for (const auto& member : object_) {
        if (member.first == key) {
            return &member.second;
        }
    }
    return nullptr;
}

const Value& Value::operator[](const std::string& key) const {
    const Value* found = find(key);
    static const Value null_value;
    return found ? *found : null_value;
}

const Value& Value::operator[](std::size_t index) const {
    static const Value null_value;
    if (type_ != Type::Array || index >= array_.size()) {
        return null_value;
    }
    return array_[index];
}

std::size_t Value::size() const {
    if (type_ == Type::Array) {
        return array_.size();
    }
    if (type_ == Type::Object) {
        return object_.size();
    }
    return 0;
}

bool Value::empty() const {
    return size() == 0;
}

void Value::push_back(Value value) {
    if (type_ != Type::Array) {
        type_ = Type::Array;
        array_.clear();
    }
    array_.push_back(std::move(value));
}

void Value::set(const std::string& key, Value value) {
    if (type_ != Type::Object) {
        type_ = Type::Object;
        object_.clear();
    }
    for (auto& member : object_) {
        if (member.first == key) {
            member.second = std::move(value);
            return;
        }
    }
    object_.emplace_back(key, std::move(value));
}

const Value& Value::at_path(const std::string& dotted_path) const {
    static const Value null_value;
    const Value* current = this;
    std::size_t start = 0;
    while (start <= dotted_path.size()) {
        const auto dot = dotted_path.find('.', start);
        const auto key = dotted_path.substr(
            start, dot == std::string::npos ? std::string::npos : dot - start);
        current = current->find(key);
        if (!current) {
            return null_value;
        }
        if (dot == std::string::npos) {
            break;
        }
        start = dot + 1;
    }
    return *current;
}

void Value::dump_to(std::string& out) const {
    switch (type_) {
        case Type::Null:
            out += "null";
            break;
        case Type::Bool:
            out += bool_ ? "true" : "false";
            break;
        case Type::Number: {
            if (number_ == static_cast<double>(static_cast<int64_t>(number_)) &&
                std::fabs(number_) < 9.0e15) {
                out += std::to_string(static_cast<int64_t>(number_));
            }
            else {
                char buffer[40]{};
                std::snprintf(buffer, sizeof(buffer), "%.17g", number_);
                out += buffer;
            }
            break;
        }
        case Type::String:
            dump_string(string_, out);
            break;
        case Type::Array: {
            out.push_back('[');
            bool first = true;
            for (const auto& item : array_) {
                if (!first) {
                    out.push_back(',');
                }
                first = false;
                item.dump_to(out);
            }
            out.push_back(']');
            break;
        }
        case Type::Object: {
            out.push_back('{');
            bool first = true;
            for (const auto& member : object_) {
                if (!first) {
                    out.push_back(',');
                }
                first = false;
                dump_string(member.first, out);
                out.push_back(':');
                member.second.dump_to(out);
            }
            out.push_back('}');
            break;
        }
    }
}

std::string Value::dump() const {
    std::string out;
    out.reserve(64);
    dump_to(out);
    return out;
}

bool parse(const std::string& text, Value& out, std::string& error) {
    Parser parser(text);
    return parser.parse(out, error);
}

Value parse_or_null(const std::string& text) {
    Value value;
    std::string error;
    if (!parse(text, value, error)) {
        return Value();
    }
    return value;
}

std::string json_escape(const std::string& input) {
    std::string out;
    dump_string(input, out);
    return out;
}

} // namespace platform::json
