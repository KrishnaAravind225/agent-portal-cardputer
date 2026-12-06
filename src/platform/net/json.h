/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace platform::json {

// Minimal, dependency-free JSON value used for the agent API payloads.
// Strings are kept as UTF-8. Object keys are kept in insertion order so
// serialized output is deterministic.
class Value {
public:
    enum class Type {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>;

    Value();
    Value(std::nullptr_t);
    Value(bool value);
    Value(int value);
    Value(int64_t value);
    Value(double value);
    Value(const char* value);
    Value(std::string value);
    explicit Value(Array array);
    explicit Value(Object object);

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Number; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }

    // Typed accessors. Missing or wrongly typed values fall back to defaults.
    bool bool_value(bool fallback = false) const;
    int64_t int_value(int64_t fallback = 0) const;
    double double_value(double fallback = 0.0) const;
    const std::string& string_value() const;
    std::string string_value(const std::string& fallback) const;

    const Array& array_items() const { return array_; }
    const Object& object_items() const { return object_; }

    // Object helpers.
    bool has(const std::string& key) const;
    const Value* find(const std::string& key) const;
    const Value& operator[](const std::string& key) const;
    const Value& operator[](std::size_t index) const;

    // Array helpers.
    std::size_t size() const;
    bool empty() const;
    void push_back(Value value);

    // Object mutation (insertion order preserved, existing key replaced).
    void set(const std::string& key, Value value);

    // Returns the path a->b->c or default_value when any hop is missing.
    const Value& at_path(const std::string& dotted_path) const;

    std::string dump() const;

private:
    void dump_to(std::string& out) const;

    Type type_{Type::Null};
    bool bool_{false};
    double number_{0.0};
    std::string string_{};
    Array array_{};
    Object object_{};
};

// Parses a JSON document. Returns false and fills error on failure.
bool parse(const std::string& text, Value& out, std::string& error);

// Convenience wrapper returning a Null value on parse failure.
Value parse_or_null(const std::string& text);

// UTF-8 aware helpers used by the base64 / query-string code.
std::string json_escape(const std::string& input);

} // namespace platform::json
