#pragma once

// What the code tools/idl/gen_cpp.py generates is built on: reading and writing each IDL type
// from and to YAML, and the tables that describe a schema (field names, defaults, ranges, units,
// docs). Generated code calls read() and write() per field; a program calls load() and dump().
// See docs/config/schema.html.

#include <engine/config/document.hpp>

#include <ryml.hpp>
#include <ryml_std.hpp>

#include <charconv>
#include <concepts>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace config {

// ---- Describing a schema: generated per struct and enum ------------------------------------

struct FieldInfo {
        std::string_view name;
        std::string_view type;          // as written in the IDL: "unsigned long", "sequence<Pack>"
        std::string_view default_value; // as written in @default; empty when there is none
        std::optional<double> min;
        std::optional<double> max;
        std::string_view unit;
        std::string_view doc;
        bool optional = false;
};

struct StructInfo {
        std::string_view name; // IDL-scoped: "engine::Assets"
        std::string_view doc;
        std::span<const FieldInfo> fields;
};

struct EnumInfo {
        std::string_view name;
        std::string_view doc;
        std::span<const std::string_view> names; // value i is names[i]
};

// Specialized by the generated code for each struct / enum.
template <class T>
const StructInfo& structInfo();
template <class T>
const EnumInfo& enumInfo();

template <class E>
    requires std::is_enum_v<E>
std::string_view name(E value) {
    const auto names = enumInfo<E>().names;
    const auto index = static_cast<std::size_t>(value);
    return index < names.size() ? names[index] : std::string_view("?");
}

template <class E>
    requires std::is_enum_v<E>
std::optional<E> fromName(std::string_view text) {
    const auto names = enumInfo<E>().names;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == text) {
            return static_cast<E>(i);
        }
    }
    return std::nullopt;
}

// ---- Reading ----------------------------------------------------------------------------------

// @range / @min / @max, checked after a number is read.
struct Limits {
        std::optional<double> min;
        std::optional<double> max;
};

template <class T>
struct IsVector : std::false_type {};
template <class T>
struct IsVector<std::vector<T>> : std::true_type {};
template <class T>
struct IsOptional : std::false_type {};
template <class T>
struct IsOptional<std::optional<T>> : std::true_type {};

namespace detail {
inline std::string_view scalar(ryml::ConstNodeRef node) {
    const ryml::csubstr value = node.val();
    return {value.str, value.len};
}

template <class T>
bool readNumber(Reader& reader, ryml::ConstNodeRef node, T& out) {
    const std::string_view text = scalar(node);
    const char* end = text.data() + text.size();
    if constexpr (std::floating_point<T>) {
        double value = 0;
        const auto [ptr, ec] = std::from_chars(text.data(), end, value);
        if (ec != std::errc() || ptr != end || text.empty()) {
            reader.error(node, "`" + std::string(text) + "` is not a number");
            return false;
        }
        out = static_cast<T>(value);
    } else {
        using Wide = std::conditional_t<std::is_signed_v<T>, long long, unsigned long long>;
        Wide value = 0;
        const char* begin = text.data();
        if (std::is_unsigned_v<T> && !text.empty() && text.front() == '-') {
            reader.error(node, "`" + std::string(text) + "` is negative; expected a whole number from 0");
            return false;
        }
        const auto [ptr, ec] = std::from_chars(begin, end, value);
        if (ec == std::errc::result_out_of_range || (ec == std::errc() && ptr == end && !std::in_range<T>(value))) {
            reader.error(node, "`" + std::string(text) + "` is out of range for this field");
            return false;
        }
        if (ec != std::errc() || ptr != end || text.empty()) {
            reader.error(node, "`" + std::string(text) + "` is not a whole number");
            return false;
        }
        out = static_cast<T>(value);
    }
    return true;
}
} // namespace detail

// Reads node into out. On an error it is reported and out keeps its value (the default).
// Returns whether out was set.
template <class T>
bool read(Reader& reader, ryml::ConstNodeRef node, T& out, const Limits& limits = {});

template <class T>
bool read(Reader& reader, ryml::ConstNodeRef node, T& out, const Limits& limits) {
    if constexpr (IsOptional<T>::value) {
        if (node.has_val() && node.val_is_null()) {
            out.reset();
            return true;
        }
        typename T::value_type value{};
        if (!read(reader, node, value, limits)) {
            return false;
        }
        out = std::move(value);
        return true;
    } else if constexpr (IsVector<T>::value) {
        if (!node.is_seq()) {
            reader.error(node, "expected a list");
            return false;
        }
        T values;
        std::size_t index = 0;
        for (ryml::ConstNodeRef child : node.children()) {
            auto scope = reader.enterIndex(index++);
            typename T::value_type value{};
            read(reader, child, value, limits); // an element with an error keeps its default
            values.push_back(std::move(value));
        }
        out = std::move(values);
        return true;
    } else if constexpr (std::is_class_v<T> && !std::is_same_v<T, std::string>) {
        if (!reader.expectMap(node)) {
            return false;
        }
        load(reader, node, out); // generated, found by argument-dependent lookup
        return true;
    } else {
        if (!node.has_val() || node.is_container()) {
            reader.error(node, "expected a single value, not a map or list");
            return false;
        }
        const std::string_view text = detail::scalar(node);
        if constexpr (std::is_same_v<T, std::string>) {
            out.assign(text);
            return true;
        } else if constexpr (std::is_same_v<T, bool>) {
            if (text == "true" || text == "True" || text == "TRUE") {
                out = true;
            } else if (text == "false" || text == "False" || text == "FALSE") {
                out = false;
            } else {
                reader.error(node, "`" + std::string(text) + "` is not true or false");
                return false;
            }
            return true;
        } else if constexpr (std::is_enum_v<T>) {
            if (const std::optional<T> value = fromName<T>(text)) {
                out = *value;
                return true;
            }
            std::string message = "`" + std::string(text) + "` is not one of:";
            for (std::string_view known : enumInfo<T>().names) {
                message += " " + std::string(known);
            }
            reader.error(node, std::move(message));
            return false;
        } else {
            static_assert(std::is_arithmetic_v<T>, "config::read: a type the IDL subset doesn't have");
            T value{};
            if (!detail::readNumber(reader, node, value)) {
                return false;
            }
            const double as_double = static_cast<double>(value);
            if (limits.min && as_double < *limits.min) {
                reader.error(node, "`" + std::string(text) + "` is below the minimum " + std::format("{}", *limits.min));
                return false;
            }
            if (limits.max && as_double > *limits.max) {
                reader.error(node, "`" + std::string(text) + "` is above the maximum " + std::format("{}", *limits.max));
                return false;
            }
            out = value;
            return true;
        }
    }
}

// Reads a whole document (its root) into out: what isn't there keeps its default.
template <class T>
void load(const Document& document, T& out, Errors& errors) {
    Reader reader(document, errors);
    read(reader, document.root(), out);
}

// ---- Writing ----------------------------------------------------------------------------------

template <class T>
void write(ryml::NodeRef node, const T& value);

// A new child of map with this key, for write() to fill. key must outlive the tree (a literal).
inline ryml::NodeRef appendChild(ryml::NodeRef map, std::string_view key) {
    ryml::NodeRef child = map.append_child();
    child.set_key(ryml::csubstr(key.data(), key.size()));
    return child;
}

template <class T>
void write(ryml::NodeRef node, const T& value) {
    if constexpr (IsVector<T>::value) {
        node.set_seq();
        for (const auto& element : value) {
            write(node.append_child(), element);
        }
    } else if constexpr (std::is_class_v<T> && !std::is_same_v<T, std::string>) {
        node.set_map();
        save(node, value); // generated, found by argument-dependent lookup
    } else if constexpr (std::is_same_v<T, std::string>) {
        node.save(ryml::csubstr(value.data(), value.size()));
    } else if constexpr (std::is_same_v<T, bool>) {
        node.save(ryml::csubstr(value ? "true" : "false"));
    } else if constexpr (std::is_enum_v<T>) {
        const std::string_view text = name(value);
        node.save(ryml::csubstr(text.data(), text.size()));
    } else if constexpr (std::is_same_v<T, signed char> || std::is_same_v<T, unsigned char>) {
        node.save(static_cast<int>(value)); // as a number, not a character
    } else {
        node.save(value);
    }
}

// The value as YAML text, every field written (defaults included).
template <class T>
std::string dump(const T& value) {
    ryml::Tree tree;
    write(tree.rootref(), value);
    return ryml::emitrs_yaml<std::string>(tree);
}

} // namespace config
