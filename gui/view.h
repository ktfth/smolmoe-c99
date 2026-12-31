// The desktop window's screens, drawn with Dear ImGui every frame: picking a
// model, opening it, the conversation, and a fatal error. The platform layer
// (platform_win32.cpp, platform_glfw.cpp) owns the window and the renderer.
#ifndef SMOLMOE_GUI_VIEW_H
#define SMOLMOE_GUI_VIEW_H

#include <functional>
#include <future>
#include <optional>
#include <string>
#include <vector>

#include "imgui.h"
#include "markdown.h"
#include "library.h"
#include "session.h"

struct Platform {
    // A native "open file" dialog; empty when the platform has none (the
    // window then shows a path field). Returns nullopt when cancelled.
    std::function<std::optional<std::string>()> pick_file;
    std::function<void(const std::string &title)> set_title;
    std::function<std::optional<std::string>()> pick_manual;
};

// Fonts and colors, rebuilt when the window's scale changes.
struct Look {
    ImFont *large = nullptr;  // titles; nullptr: the regular font
    ImFont *bold = nullptr;   // bold text and headings; nullptr: regular
    ImFont *mono = nullptr;   // inline code and code blocks; nullptr: regular
    float scale = 1.0f;       // sizes in pixels at 96 DPI are multiplied by this
    bool light = false;
};

struct FontCandidates {
    std::vector<std::string> regular;
    std::vector<std::string> bold;
    std::vector<std::string> mono;
};

// Theme and spacing for `scale`, light or dark.
void apply_style(const Look &look);

// SMOLMOE_GUI_THEME=light or dark (claro, escuro) wins over the system's choice.
bool theme_is_light(bool system_light);

// Loads the first TrueType font that exists for regular, bold and monospace
// (SMOLMOE_GUI_FONT wins for regular), at `pixel_scale` times the base size,
// with the Latin, punctuation and symbol ranges a Portuguese chat needs.
void load_fonts(float pixel_scale, const FontCandidates &candidates, Look &look);

class ChatView {
public:
    ChatView(ChatSession &session, Platform platform);

    void draw(const Look &look);           // one frame, between NewFrame() and Render()
    void drop(const std::string &path);    // a file dropped on the window
    bool animating() const;                // loading or replying: keep redrawing
    bool close_requested() const { return close_requested_; }

private:
    void refresh();
    void draw_pick();
    void draw_opening();
    void draw_failed();
    void draw_chat();
    void draw_header();
    void draw_manuals();
    void draw_consultation();
    void draw_library();
    void draw_document();
    void draw_book_search();
    void search_book(bool literal);
    void reset_book_search();
    void draw_import();
    void consult();
    void open_document(size_t index);
    void go_page(size_t index);
    bool manual_button(const char *label, bool primary = false, float width = 0, float height = 0);
    void manual_copy(const char *label, const std::string &id, const std::string &value);
    void draw_transcript(float height);
    void draw_entry(const Entry &entry, size_t index, bool last);
    void draw_input();
    void draw_status();
    void send_input();
    void title(const char *text) const;

    ChatSession &session_;
    const Platform platform_;
    Look look_;
    SessionState state_;
    std::string input_;
    std::string other_input_;  // keep Kimi and manual drafts separate
    std::string path_input_;
    std::string shown_name_;
    bool content_changed_ = false;
    bool scroll_to_bottom_ = false;
    bool focus_input_ = true;
    bool experimental_ = false, show_source_ = false;
    bool close_requested_ = false;
    int select_entry_ = -1;
    CopyFeedback copied_;
    manuals::Library library_;
    bool scanned_ = false, browse_ = false, import_dialog_ = false, reader_top_ = false;
    bool focus_search_ = false, focus_find_ = false, raw_ = false, searched_ = false;
    std::string import_path_, filter_, find_, category_, current_page_, formatted_page_, pending_drop_;
    std::vector<manuals::Answer> matches_;
    bool literal_ = false, answer_top_ = false, collapsed_ = false;
    std::string submitted_question_, return_book_;
    size_t return_page_ = 0;
    size_t page_ = 0, hit_ = 0;
    double lookup_ms_ = 0;
    std::atomic<bool> cancel_search_{false};
    std::future<std::vector<std::string>> full_search_;
    std::vector<std::string> full_hits_;
    std::string searched_text_, running_text_;
};

#endif
