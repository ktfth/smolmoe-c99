// Offline reader. Only the selected document is resident.
#ifndef SMOLMOE_GUI_LIBRARY_H
#define SMOLMOE_GUI_LIBRARY_H

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace manuals {

struct Book {
    std::string path, group, title, source, keywords;
    bool imported = false;
};

struct Answer {
    std::string text;
    size_t page = 0;
    bool summary = false;
    size_t offset = 0;  // byte offset in the first page
    size_t last_page = 0;
};

struct Example { std::string description, command; };
struct Commands {
    std::string title, source, description, language;
    std::vector<Example> examples;
};

Commands parse_commands(const std::string &answer);
std::string fold(const std::string &text);

class Library {
public:
    Library();
    Library(std::string directory, std::string personal);
    void scan();
    bool open(size_t i);
    bool attach(const Book &book, size_t page);
    bool import_file(const std::string &path);
    void close();
    std::vector<Answer> search(const std::string &question, bool literal = false);
    Answer answer(const std::string &question);
    std::vector<size_t> filter(const std::string &query) const;
    std::vector<size_t> find(const std::string &text) const;
    size_t pages() const { return offsets_.empty() ? 0 : offsets_.size() - 1; }
    std::string page(size_t i) const;
    std::string opening_fence(size_t i) const;
    const Book *current() const { return index_ < books.size() ? &books[index_] : nullptr; }
    size_t loaded_bytes() const { return body_.size(); }
    std::vector<Book> books;
    std::string error;
private:
    struct VolumeFilter {
        int64_t stamp = 0;
        std::bitset<65536> bits;
    };
    std::map<std::string, VolumeFilter> filters_;
    bool open_candidate(Library &reader, size_t i, const std::vector<std::string> &keys);
    std::vector<Answer> search_one(const std::string &question, bool literal, bool first_only);
    std::vector<Answer> search_impl(const std::string &question, bool literal, bool first_only);
    std::string directory_, personal_, body_, folded_;
    std::vector<size_t> offsets_, folded_offsets_;
    size_t index_ = std::string::npos;
};

}  // namespace manuals
#endif
