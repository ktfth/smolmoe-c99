#include "session.h"

#include <cstdio>
#include <cstring>
#include <utility>

extern "C" {
#include "platform.h"
#include "recipes.h"
#include "tldr.h"
#include "util.h"
}

namespace {

constexpr size_t kNoticeBytes = 1100;  // engine notices are at most 1024 bytes

// die() reports to the one session; a die() on the window's own thread
// (before the window exists, or while reading the command line) is shown by
// the platform layer instead.
ChatSession *g_session = nullptr;
std::thread::id g_window_thread;
void (*g_window_die)(const char *message) = nullptr;

// "qwen2.5-0.5b-instruct-q8" for .../qwen2.5-0.5b-instruct-q8.smoe; the folder's
// name for models/<name>/model.smoe, whose file name says nothing.
std::string display_name(const std::string &path) {
    const char *self = path.empty() ? self_executable_path() : nullptr;
    const std::string full = path.empty() ? (self ? self : "smolmoe") : path;
    const size_t slash = full.find_last_of("/\\");
    const std::string file = slash == std::string::npos ? full : full.substr(slash + 1);
    const size_t dot = file.rfind('.');
    // Only a file's extension goes: an alias such as "qwen-1.5b" keeps its ".5b".
    const bool extension = dot != std::string::npos && dot != 0 &&
                           (file.compare(dot, std::string::npos, ".smoe") == 0 ||
                            file.compare(dot, std::string::npos, ".exe") == 0);
    const std::string stem = extension ? file.substr(0, dot) : file;
    if (slash == std::string::npos || (stem != "model" && stem.rfind("model-", 0) != 0)) return stem;
    const std::string folder = full.substr(0, slash);
    const size_t parent = folder.find_last_of("/\\");
    const std::string name = parent == std::string::npos ? folder : folder.substr(parent + 1);
    return name.empty() ? stem : name + stem.substr(5);
}

// Bundles live in dist/ and the development executable in build/. Resolve
// relative to the executable even when launched from another working folder.
std::string local_catalogue() {
    const char *self = self_executable_path();
    if (!self) return {};
    const std::string file(self);
    const auto slash = file.find_last_of("/\\");
    if (slash == std::string::npos) return {};
    const std::string dir = file.substr(0, slash + 1);
    for (const char *suffix : {"manuais/todos.smman", "../manuais/todos.smman"}) {
        const std::string path = dir + suffix;
        if (FILE *f = open_file(path.c_str(), "rb")) {
            std::fclose(f);
            return path;
        }
    }
    return {};
}

size_t lookup(const Tldr *catalogue, const std::string &text, char *out, size_t cap, char *note, size_t note_cap) {
#ifdef _WIN32
    const BookShell shell = BOOK_POWERSHELL;
#else
    const BookShell shell = recipe_host_os() == RECIPE_MACOS ? BOOK_MACOS : BOOK_LINUX;
#endif
    return context_prefix(catalogue, 0, shell, text.c_str(), out, cap, note, note_cap);
}

}  // namespace

size_t complete_utf8(const std::string &s) {
    const size_t n = s.size();
    size_t back = 0;
    while (back < 4 && back < n && (static_cast<unsigned char>(s[n - 1 - back]) & 0xC0) == 0x80) ++back;
    if (back == n) return n;
    const unsigned char lead = static_cast<unsigned char>(s[n - 1 - back]);
    const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    return back + 1 < need ? n - 1 - back : n;
}

ChatSession::ChatSession(SessionOptions options, std::function<void()> wake)
    : options_(options), wake_(std::move(wake)) {
    g_session = this;
    manual_mem_.limit = static_cast<size_t>(256) << 20;
    if (!options_.manuais.empty()) {
        tldr_ = tldr_load_mode(options_.manuais.c_str(), &manual_mem_,
                               options_.manuais_fast ? TLDR_FAST : TLDR_PRECISE);
        if (!tldr_) die("%s", sm_last_error());
    }
}

ChatSession::~ChatSession() {
    shutdown();
    mem_release(&manual_mem_);
    if (g_session == this) g_session = nullptr;
}

void ChatSession::install_die_handler(void (*on_window_thread)(const char *message)) {
    g_window_thread = std::this_thread::get_id();
    g_window_die = on_window_thread;
    die_set_handler(&ChatSession::on_die);
}

void ChatSession::on_die(const char *message) {
    ChatSession *session = g_session;
    if (!session || std::this_thread::get_id() == g_window_thread) {
        if (g_window_die) g_window_die(message);
        return;  // die() exits
    }
    // A die() that escaped the engine still ends the process; record it first
    // and return so this thread is not parked (and its model leaked) forever.
    std::lock_guard<std::mutex> lock(session->mutex_);
    session->state_.phase = Phase::Failed;
    session->state_.error = message ? message : "";
    session->changed();
}

void ChatSession::changed() {
    ++state_.version;
    if (wake_) wake_();
}

void ChatSession::open(const std::string &path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_.phase != Phase::NoModel || worker_running_) return;
    if (worker_.joinable()) worker_.join();  // the thread of a refused file, already finished
    state_.phase = Phase::Opening;
    state_.stage = DESKTOP_CHECKING;
    state_.error.clear();
    state_.model_name = display_name(path);
    state_.phase_started = now_seconds();
    worker_running_ = true;
    changed();
    worker_ = std::thread(&ChatSession::run, this, path);
}

void ChatSession::open_manual() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_.manual) return;
    if (state_.info.continuation) {
        if (state_.phase != Phase::Ready) return;
        state_.entries.swap(other_entries_);
    } else {
        if (state_.phase != Phase::NoModel || worker_running_) return;
        state_.entries.clear();
        state_.info = DesktopInfo{};
    }
    state_.phase = Phase::Ready;
    state_.manual = true;
    state_.manual_pages = tldr_ ? tldr_page_count(tldr_) : 0;
    state_.error.clear();
    state_.portuguese = tldr_portuguese_only(tldr_) != 0;
    state_.rfc = tldr_rfc_only(tldr_) != 0;
    if (!state_.info.continuation)
        state_.model_name = state_.rfc ? "RFCs da Internet" : state_.portuguese ? "Português do Brasil" : "Manual";
    state_.last_rate = 0;
    state_.last_stopped = false;
    state_.phase_started = now_seconds();
    changed();
}

void ChatSession::close_manual() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!state_.manual) return;
    state_.manual = false;
    state_.portuguese = false;
    state_.rfc = false;
    if (state_.info.continuation) {
        state_.entries.swap(other_entries_);
    } else {
        state_.phase = Phase::NoModel;
        state_.entries.clear();
        state_.model_name.clear();
    }
    state_.phase_started = now_seconds();
    changed();
}

bool ChatSession::send(const std::string &text) { return submit(text, false); }

bool ChatSession::continue_text(const std::string &text) { return submit(text, true); }

bool ChatSession::attach_manual(const manuals::Book &book, size_t page) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!state_.manual || !state_.info.continuation) return false;
    if (!questions_.attach(book, page)) return false;
    state_.source_question.clear();
    state_.linked_title = state_.source_title = book.title;
    state_.linked_path = state_.source_path = book.path;
    state_.linked_page = state_.source_page = page;
    changed();
    return true;
}

void ChatSession::clear_source() {
    questions_.close();
    questions_.books.clear();
    state_.source_question.clear();
    state_.linked_title.clear();
    state_.linked_path.clear();
    state_.linked_page = 0;
    state_.source_title.clear();
    state_.source_path.clear();
    state_.source_page = 0;
}

void ChatSession::restore_manual() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_.phase != Phase::Ready || state_.linked_path.empty()) return;
    for (size_t i = 0; i < questions_.books.size(); ++i) {
        if (questions_.books[i].path != state_.linked_path) continue;
        if (!questions_.open(i)) state_.error = questions_.error;
        else {
            state_.source_title = state_.linked_title;
            state_.source_path = state_.linked_path;
            state_.source_page = state_.linked_page;
            state_.source_question.clear();
            state_.error.clear();
        }
        changed();
        return;
    }
}

void ChatSession::detach_manual() {
    std::lock_guard<std::mutex> lock(mutex_);
    clear_source();
    changed();
}

bool ChatSession::submit(const std::string &text, bool continuation) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_.phase != Phase::Ready || text.empty()) return false;
    if (continuation && (state_.manual || !state_.info.continuation || questions_.current())) return false;
    const bool question = state_.info.continuation && !state_.manual && !continuation;
    if (state_.manual || question) {
        // A fixed answer, at once and on this thread: no model, no worker, nothing runs.
        char reply[CONTEXT_PREFIX_MAX];
        size_t n;
        if (question) {
            state_.last_rate = 0;
            state_.last_stopped = false;
            const auto answer = questions_.answer(text);
            if (const auto *book = questions_.current()) {
                std::string result;
                if (answer.text.empty()) {
                    result = "Não encontrei uma passagem que responda a isso em " + book->title +
                             ". Tente uma palavra-chave ou o nome do recurso no idioma original.";
                } else {
                    if (state_.linked_path.empty()) {
                        state_.linked_title = book->title;
                        state_.linked_path = book->path;
                    }
                    if (book->path == state_.linked_path) state_.linked_page = answer.page;
                    state_.source_question = text;
                    state_.source_title = book->title;
                    state_.source_path = book->path;
                    state_.source_page = answer.page;
                    result = answer.summary ? answer.text : "Trecho do manual\n\n" + answer.text;
                    result += "\n\n" + std::string(answer.summary ? "Resumo em português" : "Fonte") +
                              " · " + book->title + " · pág. " + std::to_string(answer.page + 1);
                    if (answer.last_page > answer.page) result += "–" + std::to_string(answer.last_page + 1);
                }
                state_.entries.push_back({Role::User, text});
                state_.entries.push_back({Role::Assistant, std::move(result)});
                state_.error.clear();
                changed();
                return true;
            }
        }
        if (tldr_) {
            char note[160];
            n = lookup(tldr_, text, reply, sizeof(reply), note, sizeof(note));
            if (!n) {
                const char *hint = state_.rfc ? "Não encontrei essa RFC. Digite índice, HTTP/3, DNS ou RFC 8446."
                    : state_.portuguese ? "Não encontrei esse assunto. Tente crase, vírgula, porquês ou concordância verbal."
                    : "Não encontrei um trecho neste catálogo. Tente citar o assunto ou o comando pelo nome.";
                n = std::strlen(hint);
                std::memcpy(reply, hint, n + 1);
            }
        } else {
            n = manual_reply_text(text.c_str(), manual_host_os(), reply, sizeof(reply));
        }
        if (n >= sizeof(reply)) n = sizeof(reply) - 1;
        while (n && reply[n - 1] == '\n') --n;
        state_.entries.push_back({Role::User, text});
        std::string result(reply, n);
        if (question) {
            const auto commands = manuals::parse_commands(result);
            if (!commands.examples.empty()) {
                result = commands.title + " · " + commands.source + "\n\n" + commands.description;
                for (const auto &example : commands.examples)
                    result += "\n\n" + example.description + "\n```" + commands.language + "\n" + example.command + "\n```";
            }
        }
        state_.entries.push_back({Role::Assistant, std::move(result)});
        state_.error.clear();
        changed();
        return true;
    }
    state_.entries.push_back({Role::User, text});
    state_.error.clear();
    state_.phase = Phase::Busy;
    state_.phase_started = now_seconds();
    state_.last_stopped = false;
    stop_ = false;
    requests_.push_back({Request::Kind::Send, text});
    changed();
    requests_ready_.notify_one();
    return true;
}

void ChatSession::stop() { stop_ = true; }

void ChatSession::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_.phase != Phase::Ready) return;
    if (state_.manual) {
        state_.entries.clear();
        changed();
        return;
    }
    clear_source();
    state_.entries.clear();
    state_.last_rate = 0;
    state_.last_stopped = false;
    requests_.push_back({Request::Kind::Reset, {}});
    changed();
    requests_ready_.notify_one();
}

std::optional<SessionState> ChatSession::changed_since(uint64_t seen) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_.version == seen) return std::nullopt;
    return state_;
}

bool ChatSession::shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
        stop_ = true;
    }
    requests_ready_.notify_all();
    if (worker_.joinable()) worker_.join();
    return true;
}

void ChatSession::run(std::string path) {
    DesktopOptions o{};
    char err[DESKTOP_ERROR_BYTES];
    o.path = path.empty() ? nullptr : path.c_str();
    o.context = options_.context;
    o.threads = options_.threads;
    o.no_tools = tldr_ != nullptr ? 1 : 0;  // as the evaluation of the manuals ran (--no-tools)
    // Field by field (C++17 has no designated initializers): a field added to
    // EngineSink starts zeroed here instead of breaking the build.
    o.sink = EngineSink{};
    o.sink.ctx = this;
    o.sink.text = on_text;
    o.sink.reply_end = on_reply_end;
    o.sink.notice = on_notice;
    o.sink.stop = on_stop;
    o.sink.progress = nullptr; // the window shows its stages (o.stage) instead
    o.stage = on_stage;
    Desktop *desktop = desktop_open(&o, err);
    if (!desktop) {
        // A refused file: back to the first screen, ready for another one at once.
        std::lock_guard<std::mutex> lock(mutex_);
        state_.phase = Phase::NoModel;
        state_.error = err;
        state_.model_name.clear();
        state_.phase_started = now_seconds();
        worker_running_ = false;
        changed();
        return;
    }
    DesktopInfo info{};
    desktop_info(desktop, &info);
    std::string warning;
    if (info.continuation && !tldr_) {
        const std::string path = local_catalogue();
        if (!path.empty()) {
            tldr_ = tldr_load_mode(path.c_str(), &manual_mem_, options_.manuais_fast ? TLDR_FAST : TLDR_PRECISE);
            if (!tldr_) {
                warning = "Não foi possível abrir todos.smman. O manual básico continua disponível.";
                mem_release(&manual_mem_);
                sm_set(SM_OK, "%s", "");
            }
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.phase = Phase::Ready;
        state_.info = info;
        state_.manual_pages = tldr_ ? tldr_page_count(tldr_) : 0;
        state_.error = warning;
        state_.phase_started = now_seconds();
        changed();
    }
    serve(desktop);
    desktop_close(desktop);
    std::lock_guard<std::mutex> lock(mutex_);
    worker_running_ = false;
}

void ChatSession::serve(Desktop *desktop) {
    for (;;) {
        Request request;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            requests_ready_.wait(lock, [this] { return quit_ || !requests_.empty(); });
            if (quit_) return;
            request = std::move(requests_.front());
            requests_.pop_front();
        }
        DesktopInfo before{}, after{};
        int rc = 1;
        desktop_info(desktop, &before);
        if (request.kind == Request::Kind::Send) {
            // The automatically discovered catalogue is for direct lookup only.
            const std::string message = options_.manuais.empty() ? request.text : with_tldr(request.text);
            rc = desktop_send(desktop, message.data(), message.size());
        } else {
            desktop_reset(desktop);
        }
        desktop_info(desktop, &after);
        std::lock_guard<std::mutex> lock(mutex_);
        state_.info = after;
        if (request.kind == Request::Kind::Send) {
            if (rc < 0) {
                state_.error = sm_last_error();
                state_.entries.push_back({Role::Notice, state_.error});
                state_.last_stopped = true;
                state_.last_rate = 0;
            } else {
                const double seconds = after.decode_seconds - before.decode_seconds;
                const uint32_t tokens = after.generated - before.generated;
                state_.error.clear();
                state_.last_rate = seconds > 0 ? tokens / seconds : 0;
                state_.last_stopped = after.stopped != 0;
            }
            state_.phase = Phase::Ready;
            state_.phase_started = now_seconds();
        }
        changed();
    }
}

// The message after the examples of the manual of the command it names or of the task it matches, as in the
// terminal's chat (context_prefix, without the command book); the transcript keeps what was typed and a notice
// says which manual came.
std::string ChatSession::with_tldr(const std::string &text) {
    if (!tldr_) return text;
    char prefix[CONTEXT_PREFIX_MAX], note[160];
    const size_t len = lookup(tldr_, text, prefix, sizeof(prefix), note, sizeof(note));
    if (!len) return text;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.entries.push_back({Role::Notice, note});
        changed();
    }
    return std::string(prefix, len) + text;
}

void ChatSession::on_text(void *ctx, const unsigned char *bytes, uint32_t n) {
    auto *session = static_cast<ChatSession *>(ctx);
    if (!n) return;
    std::lock_guard<std::mutex> lock(session->mutex_);
    auto &entries = session->state_.entries;
    if (entries.empty() || entries.back().role != Role::Assistant) entries.push_back({Role::Assistant, {}});
    entries.back().text.append(reinterpret_cast<const char *>(bytes), n);
    session->changed();
}

void ChatSession::on_reply_end(void *ctx) {
    auto *session = static_cast<ChatSession *>(ctx);
    std::lock_guard<std::mutex> lock(session->mutex_);
    auto &entries = session->state_.entries;
    if (!entries.empty() && entries.back().role == Role::Assistant) {
        std::string &text = entries.back().text;
        text.resize(complete_utf8(text));  // a reply stopped inside a character
        while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) text.pop_back();
    }
    session->changed();
}

void ChatSession::on_notice(void *ctx, const char *line) {
    auto *session = static_cast<ChatSession *>(ctx);
    char text[kNoticeBytes];
    desktop_notice_text(line, text, sizeof(text));
    std::lock_guard<std::mutex> lock(session->mutex_);
    session->state_.entries.push_back({Role::Notice, text});
    session->changed();
}

int ChatSession::on_stop(void *ctx) { return static_cast<ChatSession *>(ctx)->stop_.load() ? 1 : 0; }

void ChatSession::on_stage(void *ctx, DesktopStage stage) {
    auto *session = static_cast<ChatSession *>(ctx);
    std::lock_guard<std::mutex> lock(session->mutex_);
    session->state_.stage = stage;
    session->changed();
}
