// The desktop window's Manual mode without a window (gui/session.cpp and
// gui/args.cpp, no Dear ImGui, no GLFW, no model): it opens from the first
// screen, answers at once with manual.h, starts over and goes back, and the
// command line takes --manual. Nothing here runs a command.
#include <cstdio>
#include <cstring>
#include <string>

#include "args.h"
#include "session.h"

namespace {

int failures = 0;

void check(bool ok, const char *what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

SessionState state(const ChatSession &s) { return *s.changed_since(UINT64_MAX); }

}  // namespace

int main() {
    {
        ChatSession session(SessionOptions{}, nullptr);
        check(!session.send("qual a versão do kernel?"), "nothing answers before a mode is chosen");
        session.open_manual();
        SessionState st = state(session);
        check(st.phase == Phase::Ready && st.manual && st.model_name == "Manual", "Manual opens without a model");
        check(session.send("No Linux, quais pastas ocupam mais espaço?"), "Manual takes a message");
        st = state(session);
        check(st.phase == Phase::Ready, "the answer is immediate: never Busy");
        check(st.entries.size() == 2 && st.entries[0].role == Role::User && st.entries[1].role == Role::Assistant,
              "a question and its answer");
        const std::string &a = st.entries[1].text;
        check(a.find("    du -h --max-depth=1 . | sort -h") != std::string::npos, "the Linux command");
        check(a.find("Fonte: du(1)") != std::string::npos && a.find("não executa") != std::string::npos,
              "source and the never-runs line");
        check(a.back() != '\n', "no trailing newline in the bubble");
        check(session.send("como libero espaço no disco?"), "a change request is answered");
        check(state(session).entries.back().text.find("Só sugiro comandos que leem") != std::string::npos,
              "and refused");
        check(session.send("qual a capital da França?"), "out of scope is answered");
        check(state(session).entries.back().text.find("fora do Manual") != std::string::npos, "with the scope");
        session.reset();
        check(state(session).entries.empty() && state(session).manual, "Nova conversa keeps the Manual");
        session.close_manual();
        st = state(session);
        check(st.phase == Phase::NoModel && !st.manual && st.entries.empty(), "Sair do Manual goes back");
        check(!session.send("qual a versão do kernel?"), "and answers nothing there");
        session.open_manual();
        check(state(session).manual, "Manual opens again");
        session.shutdown();
    }
    {
        char a0[] = "smolmoe-gui", a1[] = "--manual";
        char *argv[] = {a0, a1, nullptr};
        const GuiArgs args = parse_gui_args(2, argv);
        check(args.manual && args.model.empty(), "--manual");
        check(std::strstr(gui_usage(), "--manual") != nullptr, "--help lists --manual");
    }
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::puts("gui session (Manual): ok");
    return 0;
}
