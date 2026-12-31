#include "library.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

extern "C" {
#include "platform.h"
#include "sha256.h"
#include "textfold.h"
}

namespace manuals {
namespace fs = std::filesystem;
namespace {

constexpr size_t max_bytes = 16u << 20;
constexpr size_t page_bytes = 2400;

bool valid(const std::string &s) {
    // Reject binary data, overlong UTF-8, surrogate code points and truncated sequences.
    const auto *p = reinterpret_cast<const unsigned char *>(s.data());
    const auto *end = p + s.size();
    while (p < end) {
        const unsigned c = *p++;
        if (c < 128) {
            if (c < 32 && c != '\n' && c != '\r' && c != '\t' && c != '\f') return false;
            continue;
        }
        if (c < 194 || c > 244 || p == end) return false;
        if ((c == 224 && *p < 160) || (c == 237 && *p >= 160) ||
            (c == 240 && *p < 144) || (c == 244 && *p >= 144)) return false;
        for (int n = c < 224 ? 1 : c < 240 ? 2 : 3; n; --n)
            if (p == end || (*p++ & 192) != 128) return false;
    }
    return true;
}

std::string field(std::string s) {
    for (auto &ch : s) if (static_cast<unsigned char>(ch) < 32) ch = ' ';
    return s;
}

bool metadata(std::istream &in, Book &book) {
    char buf[4096];
    if (!in.getline(buf, sizeof(buf)) || !valid(buf)) return false;
    std::istringstream line(buf);
    std::string magic;
    if (!std::getline(line, magic, '\t') || magic != "SMDOC1" || !std::getline(line, book.group, '\t') ||
        !std::getline(line, book.title, '\t') || !std::getline(line, book.source) || book.title.empty()) return false;
    book.keywords = fold(book.title + " " + fs::u8path(book.path).stem().u8string());
    if (book.title.find("ECMA-262") != std::string::npos) book.keywords += " javascript ecma 262 es2026";
    if (book.title.find("ECMA-402") != std::string::npos) book.keywords += " javascript ecma 402 intl";
    return true;
}

bool read_body(std::ifstream &in, std::string &body, std::string &error) {
    const auto start = in.tellg();
    in.seekg(0, std::ios::end);
    const auto len = in.tellg() - start;
    if (start < 0 || len <= 0 || len > static_cast<std::streamoff>(max_bytes)) {
        error = "Escolha um documento não vazio de até 16 MiB.";
        return false;
    }
    in.seekg(start);
    body.resize(static_cast<size_t>(len));
    if (!in.read(body.data(), len) || !valid(body) || body.find_first_not_of(" \t\r\n\f") == std::string::npos) {
        error = "O documento precisa conter texto em UTF-8. Verifique o formato e tente novamente.";
        return false;
    }
    return true;
}

}  // namespace

std::string fold(const std::string &text) {
    // Preserve non-Latin characters instead of folding unrelated UTF-8 to question marks.
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned char ch = static_cast<unsigned char>(text[i]);
        if (ch == 0xc3 && i + 1 < text.size()) {
            char src[] = {text[i], text[i+1], 0}, dst[4]{};
            if (text_fold(src, dst, sizeof(dst)) && dst[0] != '?') {
                ch = static_cast<unsigned char>(dst[0]);
                ++i;
            }
        }
        if (ch <= 32) {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else out += static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

Commands parse_commands(const std::string &answer) {
    Commands result;
    const std::string prefix = "Exemplos do manual de ";
    const size_t start = answer.find(" (", prefix.size());
    const size_t fence = answer.find("\n```");
    if (answer.compare(0, prefix.size(), prefix) || start == std::string::npos || fence == std::string::npos) return {};
    const auto end = answer.find(')', start);
    if (end >= fence || start >= fence) return {};
    result.title = answer.substr(prefix.size(), start - prefix.size());
    result.source = answer.substr(start + 2, end - start - 2);
    if (end + 3 < fence) result.description = answer.substr(end + 3, fence - end - 3);
    std::istringstream lines(answer.substr(fence + 4));
    std::getline(lines, result.language);
    std::string line, description;
    while (std::getline(lines, line)) {
        if (line == "```") break;
        if (line.rfind("# ", 0) == 0) description = line.substr(2);
        else if (!line.empty()) {
            result.examples.push_back({description, line});
            description.clear();
        }
    }
    return result;
}

Library::Library() {
    std::error_code ec;
    const char *self = self_executable_path();
    if (self) {
        const auto dir = fs::u8path(self).parent_path();
        for (const auto &root : {dir, dir.parent_path()}) {
            const auto candidate = root / "manuais" / "biblioteca";
            if (fs::is_directory(candidate, ec)) {
                directory_ = candidate.u8string();
                break;
            }
        }
    }
    char home[4096];
#ifdef _WIN32
    if (env_utf8("LOCALAPPDATA", home, sizeof(home)) == 1) personal_ = (fs::u8path(home) / "SmolMoE" / "manuais").u8string();
#else
    if (env_utf8("XDG_DATA_HOME", home, sizeof(home)) == 1 && *home)
        personal_ = (fs::u8path(home) / "smolmoe" / "manuais").u8string();
    else if (env_utf8("HOME", home, sizeof(home)) == 1)
        personal_ = (fs::u8path(home) / ".local/share/smolmoe/manuais").u8string();
#endif
}

Library::Library(std::string directory, std::string personal)
    : directory_(std::move(directory)), personal_(std::move(personal)) {}

void Library::scan() {
    close();
    filters_.clear();
    error.clear();
    books.clear();
    for (const auto *root : {&personal_, &directory_}) {
        if (root->empty()) continue;
        std::error_code ec;
        if (root == &directory_) {
            // One small read instead of opening every volume, especially on cold Windows caches.
            std::ifstream index(fs::u8path(*root) / "index.tsv", std::ios::binary);
            if (index) {
                char row[4608];
                while (index.getline(row, sizeof(row))) {
                    std::istringstream fields(row);
                    std::string name;
                    if (!std::getline(fields, name, '\t') || name.size() < 7 ||
                        name.compare(name.size()-6, 6, ".smdoc") != 0 ||
                        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-.") != std::string::npos) continue;
                    Book book;
                    book.path = (fs::u8path(*root) / name).u8string();
                    if (metadata(fields, book)) books.push_back(std::move(book));
                }
                continue;
            }
        }
        for (fs::directory_iterator it(fs::u8path(*root), ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() != ".smdoc" || !it->is_regular_file(ec) || it->is_symlink(ec)) continue;
            std::ifstream in(it->path(), std::ios::binary);
            Book book;
            book.path = it->path().u8string();
            book.imported = root == &personal_;
            if (metadata(in, book)) books.push_back(std::move(book));
        }
    }
    std::sort(books.begin(), books.end(), [](const Book &a, const Book &b) {
        if (a.imported != b.imported) return a.imported;
        return a.title < b.title;
    });
}

void Library::close() {
    index_ = std::string::npos;
    std::string().swap(body_);
    std::string().swap(folded_);
    offsets_.clear();
    folded_offsets_.clear();
}

bool Library::attach(const Book &book, size_t page_number) {
    Library next(directory_, "");
    if (!book.imported && book.group == "TypeScript") next.scan();
    size_t i = 0;
    while (i < next.books.size() && next.books[i].path != book.path) ++i;
    if (i == next.books.size()) next.books.push_back(book);
    if (!next.open(i) || page_number >= next.pages()) return false;
    next.filters_.swap(filters_);
    next.personal_ = personal_;
    *this = std::move(next);
    return true;
}

bool Library::open(size_t i) {
    error.clear();
    if (i >= books.size()) return false;
    std::error_code ec;
    const auto path = fs::u8path(books[i].path);
    if (!fs::is_regular_file(fs::symlink_status(path, ec))) {
        error = "Arquivo indisponível. Confira a instalação da biblioteca.";
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    Book check;
    if (!metadata(in, check) || check.title != books[i].title || check.source != books[i].source ||
        check.group != books[i].group) {
        error = "O arquivo mudou ou não está disponível. Atualize a biblioteca.";
        return false;
    }
    std::string content;
    if (!read_body(in, content, error)) return false;
    close();
    body_.swap(content);
    index_ = i;
    folded_.reserve(body_.size());
    for (size_t pos = 0; pos < body_.size();) {
        offsets_.push_back(pos);
        folded_offsets_.push_back(folded_.size());
        size_t end = std::min(pos + page_bytes, body_.size());
        if (end < body_.size()) {
            const size_t line = body_.rfind('\n', end - 1);
            if (line != std::string::npos && line >= pos + page_bytes / 2) end = line + 1;
            else while ((static_cast<unsigned char>(body_[end]) & 192) == 128) --end;
        }
        auto part = fold(body_.substr(pos, end - pos));
        if (pos && (std::string(" \t\r\n").find(body_[pos - 1]) != std::string::npos ||
                    std::string(" \t\r\n").find(body_[pos]) != std::string::npos)) folded_ += ' ';
        folded_ += part;
        pos = end;
    }
    offsets_.push_back(body_.size());
    return true;
}

std::vector<size_t> Library::filter(const std::string &query) const {
    std::vector<size_t> matches;
    const std::string needle = fold(query);
    for (size_t i = 0; i < books.size(); ++i)
        if (needle.empty() || books[i].keywords.find(needle) != std::string::npos) matches.push_back(i);
    return matches;
}

std::vector<size_t> Library::find(const std::string &query) const {
    const auto needle = fold(query);
    std::vector<size_t> hits;
    if (needle.empty()) return hits;
    size_t pos = 0;
    while ((pos = folded_.find(needle, pos)) != std::string::npos) {
        auto next = std::upper_bound(folded_offsets_.begin(), folded_offsets_.end(), pos);
        hits.push_back(static_cast<size_t>(next - folded_offsets_.begin() - 1));
        if (next == folded_offsets_.end()) break;
        pos = *next;
    }
    return hits;
}

std::string Library::page(size_t i) const {
    if (i >= pages()) return {};
    return body_.substr(offsets_[i], offsets_[i + 1] - offsets_[i]);
}

// Preserve the renderer's fence state across pages without adding bytes
// to the original text, search index, or clipboard.
std::string Library::opening_fence(size_t i) const {
    if (!i || i >= pages()) return {};
    const size_t limit = offsets_[i];
    size_t start = std::string::npos;
    for (size_t pos = 0; (pos = body_.find("```", pos)) < limit;) {
        size_t line = pos;
        while (line && pos - line < 3 && body_[line-1] == ' ') --line;
        if (!line || body_[line-1] == '\n') {
            start = start == std::string::npos ? pos : std::string::npos;
            pos = body_.find('\n', pos);
            if (pos == std::string::npos) break;
        } else pos += 3;
    }
    if (start == std::string::npos) return {};
    const size_t end = body_.find_first_of(" \t\r\n", start);
    if (end == std::string::npos || end - start > 48) return "```\n";
    return body_.substr(start, end - start) + "\n";
}

bool Library::import_file(const std::string &path) {
    error.clear();
    const auto file = fs::u8path(path);
    const auto ext = fold(file.extension().u8string());
    if (ext != ".txt" && ext != ".md" && ext != ".markdown") {
        error = "Formato incompatível. Escolha um arquivo TXT, MD ou Markdown.";
        return false;
    }
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        error = "Não foi possível abrir o arquivo selecionado.";
        return false;
    }
    std::ifstream input(file, std::ios::binary);
    std::string body;
    if (!read_body(input, body, error)) return false;
    if (body.rfind("\xef\xbb\xbf", 0) == 0) body.erase(0, 3);
    if (body.find_first_not_of(" \t\r\n\f") == std::string::npos) {
        error = "O documento está vazio.";
        return false;
    }
    const std::string title = field(file.stem().u8string());
    const std::string header = "SMDOC1\tMeus manuais\t" + title + "\t" + field(file.filename().u8string()) + "\n";
    if (header.size() >= 4096 || !valid(header) || personal_.empty()) {
        error = "Não foi possível preparar o manual. Confira o nome e a pasta de dados do usuário.";
        return false;
    }
    char id[65];
    sha256_hex(body.data(), body.size(), 32, id);
    auto dir = fs::u8path(personal_);
    fs::create_directories(dir, ec);
    const auto dest = dir / (std::string(id) + ".smdoc");
    if (!ec && !fs::exists(dest, ec) && !ec) {
        auto temp = dest;
        temp += "." + std::to_string(process_id()) + ".tmp";
        std::ofstream out(temp, std::ios::binary);
        out << header << body;
        out.close();
        if (out) fs::rename(temp, dest, ec);
        if (!out || ec) fs::remove(temp, ec);
    }
    scan();
    for (size_t i = 0; i < books.size(); ++i) if (books[i].path == dest.u8string()) return open(i);
    error = "Não foi possível gravar o manual na pasta local. Confira o espaço e as permissões.";
    return false;
}

}  // namespace manuals
