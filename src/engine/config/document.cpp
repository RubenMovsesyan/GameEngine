#include <engine/config/document.hpp>

#include <ryml_std.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace config {

namespace {

// ryml's error handlers must not return. Ours throw, and Document::parse catches: a config
// with a syntax error is reported, never an abort.
struct SyntaxError {
        std::string message;
        Location location;
};

Location fromRyml(const ryml::Location& location) {
    // ryml counts lines from 0, columns from 0; npos when unknown.
    Location out;
    if (location.line != ryml::npos) {
        out.line = location.line + 1;
    }
    if (location.col != ryml::npos) {
        out.column = location.col + 1;
    }
    return out;
}

[[noreturn]] void onParseError(ryml::csubstr message, const ryml::ErrorDataParse& data, void*) {
    throw SyntaxError{std::string(message.str, message.len), fromRyml(data.ymlloc)};
}

[[noreturn]] void onBasicError(ryml::csubstr message, const ryml::ErrorDataBasic& data, void*) {
    throw SyntaxError{std::string(message.str, message.len), fromRyml(data.location)};
}

[[noreturn]] void onVisitError(ryml::csubstr message, const ryml::ErrorDataVisit&, void*) {
    // Reading a node the wrong way: a bug in the reader, not the config.
    throw std::logic_error("config: " + std::string(message.str, message.len));
}

ryml::Callbacks callbacks() {
    ryml::Callbacks out;
    out.set_error_parse(&onParseError);
    out.set_error_basic(&onBasicError);
    out.set_error_visit(&onVisitError);
    return out;
}

std::size_t editDistance(std::string_view a, std::string_view b) {
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) {
        row[j] = j;
    }
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t diagonal = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t above = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = above;
        }
    }
    return row[b.size()];
}

} // namespace

std::string Error::format() const {
    std::string out = file.empty() ? std::string("<config>") : file;
    if (line != 0) {
        out += ":" + std::to_string(line);
        if (column != 0) {
            out += ":" + std::to_string(column);
        }
    }
    out += ": ";
    if (!path.empty()) {
        out += path + ": ";
    }
    return out + message;
}

std::string Errors::format() const {
    std::string out;
    for (const Error& error : errors_) {
        out += error.format() + "\n";
    }
    return out;
}

struct Document::State {
        std::string file;
        std::string text; // the parser's positions point into this; never moved once parsed
        ryml::EventHandlerTree handler{callbacks()};
        ryml::Parser parser{&handler, ryml::ParserOptions().locations(true)};
        ryml::Tree tree{callbacks()};
        bool positions = true;
};

Document::Document(std::unique_ptr<State> state) : state_(std::move(state)) {}
Document::Document(Document&&) noexcept = default;
Document& Document::operator=(Document&&) noexcept = default;
Document::~Document() = default;

Document Document::parse(std::string file, std::string_view text, Errors& errors, bool positions) {
    auto state = std::make_unique<State>();
    state->file = std::move(file);
    state->positions = positions;
    state->text.assign(text);
    try {
        ryml::parse_in_place(&state->parser, ryml::to_csubstr(state->file), ryml::to_substr(state->text), &state->tree);
    } catch (const SyntaxError& error) {
        const Location at = positions ? error.location : Location{};
        errors.add({state->file, at.line, at.column, "", "YAML syntax: " + error.message});
        state->tree.clear();
        state->tree.clear_arena();
    }
    // An empty text (or one only of comments) parses to a root with no type: read it as an
    // empty map, so every key keeps its default.
    if (state->tree.empty() || state->tree.crootref().type() == ryml::NOTYPE) {
        state->tree.rootref().set_map();
    }
    return Document(std::move(state));
}

Document Document::load(const std::filesystem::path& path, Errors& errors) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        errors.add({path.string(), 0, 0, "", "can't read the file"});
        return parse(path.string(), "", errors);
    }
    std::ostringstream text;
    text << in.rdbuf();
    return parse(path.string(), text.str(), errors);
}

const std::string& Document::file() const { return state_->file; }

ryml::ConstNodeRef Document::root() const { return state_->tree.crootref(); }

Location Document::location(ryml::ConstNodeRef node) const {
    if (node.invalid() || state_->text.empty() || !state_->positions) {
        return {};
    }
    return fromRyml(node.location(state_->parser));
}

void Reader::error(ryml::ConstNodeRef node, std::string message) {
    const Location location = document_.location(node);
    errors_.add({document_.file(), location.line, location.column, path(), std::move(message)});
}

std::string Reader::path() const {
    std::string out;
    for (const std::string& part : path_) {
        if (!out.empty() && part.front() != '[') {
            out += '.';
        }
        out += part;
    }
    return out;
}

bool Reader::expectMap(ryml::ConstNodeRef node) {
    if (node.is_map()) {
        return true;
    }
    if (node.has_val() && node.val_is_null()) {
        return false; // "key:" with nothing after it: keep the defaults
    }
    error(node, "expected a map of keys");
    return false;
}

std::size_t Reader::field(ryml::ConstNodeRef child, std::span<const std::string_view> keys, std::span<bool> seen) {
    const ryml::csubstr raw = child.key();
    const std::string_view key(raw.str, raw.len);
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i] == key) {
            if (seen[i]) {
                error(child, "`" + std::string(key) + "` is given twice");
                return static_cast<std::size_t>(-1);
            }
            seen[i] = true;
            return i;
        }
    }
    std::string message = "unknown key `" + std::string(key) + "`";
    const auto nearest = std::min_element(keys.begin(), keys.end(), [&](std::string_view a, std::string_view b) {
        return editDistance(key, a) < editDistance(key, b);
    });
    if (nearest != keys.end() && editDistance(key, *nearest) <= std::max<std::size_t>(2, key.size() / 3)) {
        message += " (did you mean `" + std::string(*nearest) + "`?)";
    } else if (!keys.empty()) {
        message += " (expected one of:";
        for (std::string_view known : keys) {
            message += " " + std::string(known);
        }
        message += ")";
    }
    error(child, std::move(message));
    return static_cast<std::size_t>(-1);
}

} // namespace config
