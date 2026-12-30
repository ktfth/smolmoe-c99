// The desktop window's screens, drawn with Dear ImGui every frame: picking a
// model, opening it, the conversation, and a fatal error. The platform layer
// (platform_win32.cpp, platform_glfw.cpp) owns the window and the renderer.
#ifndef SMOLMOE_GUI_VIEW_H
#define SMOLMOE_GUI_VIEW_H

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "imgui.h"
#include "markdown.h"
#include "session.h"

struct Platform {
    // A native "open file" dialog; empty when the platform has none (the
    // window then shows a path field). Returns nullopt when cancelled.
    std::function<std::optional<std::string>()> pick_file;
    std::function<void(const std::string &title)> set_title;
    // A touch screen (Android): no Esc or Ctrl shortcuts, dragging scrolls and
    // a long press copies. edit_text opens the system's own text box on the
    // draft, which keeps accents, autocorrect and paste; its answer comes back
    // through ChatView::edited.
    bool touch = false;
    std::function<void(const std::string &draft)> edit_text;
};

// Fonts and colors, rebuilt when the window's scale changes.
struct Look {
    ImFont *large = nullptr;  // titles; nullptr: the regular font
    ImFont *bold = nullptr;   // bold text and headings; nullptr: regular
    ImFont *mono = nullptr;   // inline code and code blocks; nullptr: regular
    float scale = 1.0f;       // sizes in pixels at 96 DPI are multiplied by this
    bool light = false;
    float inset_top = 0;      // pixels the system's bars cover (Android): the screens stay clear of them
    float inset_bottom = 0;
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
    void edited(const std::string &text, bool send);  // Platform::edit_text's answer
    bool animating() const;                // loading or replying: keep redrawing
    bool close_requested() const { return close_requested_; }

private:
    void refresh();
    void draw_pick();
    void draw_opening();
    void draw_failed();
    void draw_chat();
    void draw_header();
    void draw_transcript(float height);
    void draw_entry(const Entry &entry, size_t index, bool last);
    void draw_input();
    void draw_touch_input(float width, float height);
    void drag_to_scroll();
    void draw_status();
    void send_input();
    void title(const char *text) const;

    ChatSession &session_;
    const Platform platform_;
    Look look_;
    SessionState state_;
    std::string input_;
    std::string path_input_;
    std::string shown_name_;
    bool content_changed_ = false;
    bool scroll_to_bottom_ = false;
    bool focus_input_ = true;
    bool close_requested_ = false;
    int select_entry_ = -1;
    CopyFeedback copied_;
};

#endif
