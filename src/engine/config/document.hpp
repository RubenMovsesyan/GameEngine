#pragma once

// A YAML file parsed for config loading: positions kept, so every error names a file, line and
// column. The code tools/idl/gen_cpp.py generates reads through a Reader over a Document
// (schema.hpp). See docs/config/schema.html.

#include <ryml.hpp>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace config {

// One problem found while reading a config. line and column are 1-based; 0 when unknown.
struct Error {
        std::string file;
        std::size_t line = 0;
        std::size_t column = 0;
        std::string path; // the key path, "assets.memory_budget_mb", "packs[2].name"; empty for a syntax error
        std::string message;

        // "file:line:column: path: message"
        std::string format() const;
};

// Everything wrong with a config, in the order found. Reading never stops at the first error.
class Errors {
    public:
        void add(Error error) { errors_.push_back(std::move(error)); }
        bool empty() const { return errors_.empty(); }
        std::size_t size() const { return errors_.size(); }
        const std::vector<Error>& list() const { return errors_; }
        // One error per line.
        std::string format() const;

    private:
        std::vector<Error> errors_;
};

struct Location {
        std::size_t line = 0;   // 1-based; 0 when unknown
        std::size_t column = 0; // 1-based; 0 when unknown
};

// A parsed YAML text. Doesn't move its buffers: node references stay valid as long as it lives.
class Document {
    public:
        // A syntax error goes into errors, and leaves an empty document (root() is an empty map).
        // positions = false: errors name only the file (for text that isn't a file's, such as
        // a --set argument, where "line 1" would mean nothing).
        static Document parse(std::string file, std::string_view text, Errors& errors, bool positions = true);
        // Reads and parses a file; a file that can't be read is an error too.
        static Document load(const std::filesystem::path& path, Errors& errors);

        Document(Document&&) noexcept;
        Document& operator=(Document&&) noexcept;
        ~Document();

        const std::string& file() const;
        ryml::ConstNodeRef root() const;
        // Where a node is in the text.
        Location location(ryml::ConstNodeRef node) const;

    private:
        struct State;
        explicit Document(std::unique_ptr<State> state);
        std::unique_ptr<State> state_;
};

// What a generated load() reads with: the document (for positions), the errors, and the key
// path to the node being read.
class Reader {
    public:
        Reader(const Document& document, Errors& errors) : document_(document), errors_(errors) {}

        // Reports a problem at node, under the current key path.
        void error(ryml::ConstNodeRef node, std::string message);

        // The key path while reading one child: { auto scope = reader.enter("assets"); ... }
        class Scope {
            public:
                Scope(Reader& reader, std::string part) : reader_(reader) { reader_.path_.push_back(std::move(part)); }
                ~Scope() { reader_.path_.pop_back(); }
                Scope(const Scope&) = delete;
                Scope& operator=(const Scope&) = delete;

            private:
                Reader& reader_;
        };
        Scope enter(std::string_view key) { return Scope(*this, std::string(key)); }
        Scope enterIndex(std::size_t index) { return Scope(*this, "[" + std::to_string(index) + "]"); }
        std::string path() const;

        // For a generated struct's load: node must be a map (reported otherwise).
        bool expectMap(ryml::ConstNodeRef node);
        // Which of keys child's key is. An unknown key (with the nearest known one as a
        // suggestion) or a key seen before is reported and gives npos. seen has keys.size() entries.
        std::size_t field(ryml::ConstNodeRef child, std::span<const std::string_view> keys, std::span<bool> seen);

    private:
        const Document& document_;
        Errors& errors_;
        std::vector<std::string> path_;
};

} // namespace config
