// Native, offline manuals workspace. No inference is needed to read a source.
#include "view.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <cstdlib>

#include "misc/cpp/imgui_stdlib.h"
extern "C" {
#include "platform.h"
}

namespace {
struct Ink {
    ImVec4 accent, muted, surface, tint, border, primary, on_primary;
};
Ink ink(bool light) {
    if (light)
        return {{0.02f, .35f, .35f, 1}, {.30f,.36f,.40f,1}, {1,1,1,1}, {.87f,.94f,.93f,1},
                {.81f,.85f,.85f,1}, {.01f,.34f,.34f,1}, {1,1,1,1}};
    return {{.40f,.86f,.79f,1}, {.69f,.74f,.77f,1}, {.14f,.17f,.19f,1}, {.11f,.26f,.26f,1},
            {.23f,.29f,.31f,1}, {.43f,.86f,.79f,1}, {.04f,.13f,.14f,1}};
}

void gap(float px) { ImGui::Dummy({0, px}); }
void line(const std::string &s, const ImVec4 &color) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(s.data(), s.data() + s.size());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}
void strong(const Look &look, const std::string &s) {
    if (look.bold) ImGui::PushFont(look.bold);
    ImGui::TextUnformatted(s.c_str());
    if (look.bold) ImGui::PopFont();
}
std::string clean(std::string s) {
    const auto first = s.find_first_not_of(" \r\t\n\f");
    return first == std::string::npos ? "" : s.substr(first, s.find_last_not_of(" \r\t\n\f") - first + 1);
}
void next_to(float room) {
    if (ImGui::GetItemRectMax().x + room < ImGui::GetWindowPos().x + ImGui::GetWindowWidth()) ImGui::SameLine();
}
}  // namespace

bool ChatView::manual_button(const char *label, bool primary, float width, float height) {
    const Ink c = ink(look_.light);
    ImGui::PushStyleColor(ImGuiCol_Button, primary ? c.primary : c.tint);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, primary ? c.primary : c.border);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, c.primary);
    ImGui::PushStyleColor(ImGuiCol_Text, primary ? c.on_primary : c.accent);
    const bool clicked = ImGui::Button(label, {width, height > 0 ? height : 36 * look_.scale});
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::PopStyleColor(4);
    return clicked;
}

void ChatView::manual_copy(const char *label, const std::string &id, const std::string &value) {
    ImGui::PushID(id.c_str());
    const bool copied = copied_.id == id && copied_.until > ImGui::GetTime();
    if (manual_button(copied ? "Copiado" : label)) {
        ImGui::SetClipboardText(value.c_str());
        copied_ = {id, ImGui::GetTime() + 1.5};
    }
    ImGui::PopID();
}

void ChatView::draw_manuals() {
    if (!scanned_) {
        library_.scan();
        scanned_ = true;
    }
    if (show_source_) {
        show_source_ = false;
        browse_ = true;
        for (size_t i = 0; i < library_.books.size(); ++i) {
            if (library_.books[i].path != state_.source_path) continue;
            open_document(i);
            if (library_.current()) {
                if (!state_.source_question.empty()) {
                    find_ = state_.source_question;
                    search_book(false);
                }
                if (state_.source_path != state_.linked_path) {
                    return_book_ = state_.linked_path;
                    return_page_ = state_.linked_page;
                }
                go_page(state_.source_page);
            }
            break;
        }
    }
    const float s = look_.scale;
    const Ink c = ink(look_.light);
    const float w = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_FrameBg, c.surface);
    ImGui::PushStyleColor(ImGuiCol_Separator, c.border);
    ImGui::PushStyleColor(ImGuiCol_Border, c.border);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, c.tint);
    ImGui::PushStyleColor(ImGuiCol_Header, c.tint);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12*s, 10*s));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8*s, 7*s));
    if (w > 640*s) {
        ImGui::AlignTextToFramePadding();
        strong(look_, "Manuais");
        ImGui::SameLine(0, 24*s);
    }
    const bool reading = library_.current() != nullptr;
    auto tab = [&](const std::string &label, bool active) {
        ImGui::PushStyleColor(ImGuiCol_Button, active ? c.tint : ImVec4(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, c.tint);
        ImGui::PushStyleColor(ImGuiCol_Text, active ? c.accent : c.muted);
        bool click = ImGui::Button(label.c_str(), {0,36*s});
        ImGui::PopStyleColor(3);
        return click;
    };
    if (tab("Consulta", !browse_ && !reading)) {
        library_.close();
        current_page_.clear();
        cancel_search_ = true;
        browse_ = false;
        focus_search_ = true;
    }
    ImGui::SameLine();
    if (tab("Biblioteca  " + std::to_string(library_.books.size()), browse_ || reading)) {
        library_.close();
        current_page_.clear();
        browse_ = true;
        focus_search_ = true;
    }
    const char *leave = state_.info.continuation ? "Voltar ao Kimi" : "Sair";
    const float controls = ImGui::CalcTextSize(leave).x + ImGui::CalcTextSize("+ Importar").x + 56*s;
    if (w > 490*s) ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - controls);
    if (manual_button("+ Importar")) {
        import_path_.clear();
        import_dialog_ = true;
    }
    ImGui::SameLine();
    if (manual_button(leave)) session_.close_manual();
    ImGui::Separator();
    if (!pending_drop_.empty()) {
        import_path_ = std::move(pending_drop_);
        pending_drop_.clear();
        import_dialog_ = true;
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_K)) {
        library_.close();
        current_page_.clear();
        cancel_search_ = true;
        browse_ = false;
        focus_search_ = true;
    }
    if (!library_.error.empty() && !ImGui::IsPopupOpen("Importar manual"))
        line(library_.error, c.accent);
    if (library_.current()) draw_document();
    else if (browse_) draw_library();
    else draw_consultation();
    draw_import();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
}

void ChatView::draw_import() {
    if (import_dialog_) {
        library_.error.clear();
        ImGui::OpenPopup("Importar manual");
        import_dialog_ = false;
    }
    const Ink c = ink(look_.light);
    ImGui::SetNextWindowSize({std::min(540*look_.scale, ImGui::GetWindowWidth()-24), 0});
    bool shown = true;
    if (ImGui::BeginPopupModal("Importar manual", &shown, ImGuiWindowFlags_AlwaysAutoResize)) {
        strong(look_, "Adicionar à biblioteca deste computador");
        line("TXT, MD ou Markdown em UTF-8, até 16 MiB. Arraste um arquivo para a janela ou informe o caminho.", c.muted);
        if (platform_.pick_manual && manual_button("Escolher arquivo")) {
            if (auto path = platform_.pick_manual()) {
                import_path_ = *path;
                library_.error.clear();
            }
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##arquivo", "Caminho do arquivo", &import_path_);
        line("O original fica intacto. Uma cópia pesquisável será salva na sua pasta de dados local.", c.muted);
        if (!library_.error.empty()) line(library_.error, look_.light ? ImVec4(.7f,.13f,.1f,1) : ImVec4(1,.6f,.5f,1));
        ImGui::Separator();
        ImGui::BeginDisabled(clean(import_path_).empty());
        if (manual_button("Converter e abrir", true) && library_.import_file(clean(import_path_))) {
            browse_ = true;
            filter_.clear();
            category_.clear();
            cancel_search_ = true;
            searched_text_.clear();
            raw_ = false;
            return_book_.clear();
            reset_book_search();
            go_page(0);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (manual_button("Cancelar") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            library_.error.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void ChatView::consult() {
    const std::string q = clean(input_);
    if (q.empty()) return;
    const double start = now_seconds();
    if (session_.send(q)) {
        lookup_ms_ = 1000 * (now_seconds() - start);
        reader_top_ = true;
        input_.clear();
    }
}

void ChatView::draw_consultation() {
    const Ink c = ink(look_.light);
    const float s = look_.scale;
    const bool empty = state_.entries.size() < 2;
    const float w = ImGui::GetContentRegionAvail().x;
    const float inset = std::max(0.f, (w - 860*s) / 2);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + inset);
    ImGui::BeginChild("##lookup", {w - 2*inset, 0});
    if (empty) {
        gap(18*s);
        line("CONSULTA LOCAL", c.accent);
        title("O que você quer consultar?");
        line(state_.manual_pages ? std::to_string(state_.manual_pages) + " verbetes disponíveis. Os exemplos são apenas para leitura."
                                 : "Comandos de leitura do sistema. A consulta não executa nada.", c.muted);
        gap(3*s);
    }
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(std::max(90*s, width - 119*s));
    if (focus_search_) { ImGui::SetKeyboardFocusHere(); focus_search_ = false; }
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    bool send = ImGui::InputTextWithHint("##query", "Buscar assunto, RFC ou comando     Ctrl+K", &input_,
                                         ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::PopStyleVar();
    ImGui::SameLine();
    if (manual_button("Consultar", true, 110*s) || send) consult();
    if (empty) {
        gap(4*s);
        strong(look_, "Sugestões");
        auto suggest = [&](const char *label) {
            if (manual_button(label)) { input_ = label; consult(); }
        };
        if (state_.portuguese) {
            suggest("Quando usar crase?"); next_to(145*s); suggest("Mal ou mau?"); next_to(150*s); suggest("Porquês");
        } else if (state_.rfc) {
            suggest("Índice"); next_to(120*s); suggest("HTTP/3"); next_to(110*s); suggest("QUIC");
        } else if (state_.manual_pages) {
            suggest("git status"); next_to(180*s); suggest("Quando usar crase?"); next_to(110*s);
            suggest("HTTP/3"); next_to(190*s); suggest("PostgreSQL SELECT");
        } else {
            suggest("Quais pastas ocupam mais espaço?"); next_to(250*s); suggest("Versão do kernel no Linux");
        }
        gap(14*s);
        ImGui::Separator();
        gap(3*s);
        strong(look_, "Leitura integral");
        line(state_.info.continuation ? "Abra um documento para pesquisar no texto ou fazer uma pergunta."
                                      : "Abra um documento para pesquisar no texto completo.", c.muted);
        for (const char *term : {"rfc9110", "rfc9113", "rfc9114", "ecma262", "ts-handbook-v2"}) {
            auto found = library_.filter(term);
            if (found.empty()) continue;
            const auto i = found.front();
            if (ImGui::Selectable(("  " + library_.books[i].title + "   →").c_str(), false, 0, {0,31*s}))
                open_document(i);
        }
        if (library_.books.empty()) line("Importe um documento TXT ou Markdown para começar.", c.muted);
        ImGui::EndChild();
        return;
    }
    const auto &question = state_.entries[state_.entries.size()-2].text;
    const auto &answer = state_.entries.back().text;
    auto docs = library_.filter(question);
    if (answer.rfind("RFCs da Internet", 0) == 0) {
        const auto num = answer.find("RFC ");
        if (num != std::string::npos) docs = library_.filter(answer.substr(num, 8));
    }
    const auto cmds = manuals::parse_commands(answer);
    gap(1*s);
    if (manual_button("Nova consulta")) { session_.reset(); input_.clear(); focus_search_ = true; }
    if (state_.entries.size() > 2) {
        next_to(115*s);
        if (manual_button("Recentes")) ImGui::OpenPopup("recent");
        if (ImGui::BeginPopup("recent")) {
            for (size_t i = state_.entries.size()-2; i > 0; i -= 2) {
                ImGui::PushID(static_cast<int>(i));
                const auto &old = state_.entries[i-2].text;
                if (ImGui::Selectable(old.c_str())) { input_ = old; consult(); }
                ImGui::PopID();
            }
            ImGui::EndPopup();
        }
    }
    if (width > 490*s) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(c.muted, "  Busca local   /   %.2f ms", lookup_ms_);
    }
    ImGui::BeginChild("##result", {0,0});
    if (reader_top_) { ImGui::SetScrollY(0); reader_top_ = false; }
    gap(5*s);
    if (!cmds.examples.empty()) {
        line(cmds.source + "    /    " + cmds.language, c.accent);
        title(question.c_str());
        line(cmds.description, c.muted);
        gap(3*s);
        for (size_t i=0; i<cmds.examples.size(); ++i) {
            const auto &example = cmds.examples[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::Separator();
            gap(1*s);
            std::string desc = example.description;
            desc.erase(std::remove(desc.begin(), desc.end(), static_cast<char>(96)), desc.end());
            line(desc, ImGui::GetStyleColorVec4(ImGuiCol_Text));
            const float available = ImGui::GetContentRegionAvail().x;
            if (look_.mono) ImGui::PushFont(look_.mono);
            const float height = ImGui::CalcTextSize(example.command.c_str(), nullptr, false, std::max(40.f, available-130*s)).y;
            ImGui::PushStyleColor(ImGuiCol_ChildBg, c.surface);
            ImGui::BeginChild("##cmd", {std::max(60.f,available-104*s), std::max(38*s,height+20*s)}, ImGuiChildFlags_Borders);
            ImGui::SetCursorPos({12*s,9*s});
            line(example.command, c.accent);
            ImGui::EndChild();
            ImGui::PopStyleColor();
            if (look_.mono) ImGui::PopFont();
            ImGui::SameLine();
            manual_copy("Copiar", "copy"+std::to_string(i), example.command);
            ImGui::PopID();
            gap(2*s);
        }
    } else {
        const auto br = answer.find('\n');
        if (state_.manual_pages && br != std::string::npos) {
            line(answer.substr(0, br), c.accent);
            title(question.c_str());
            gap(3*s);
            line(answer.substr(br+1), ImGui::GetStyleColorVec4(ImGuiCol_Text));
            gap(6*s);
            manual_copy("Copiar verbete", "reference", answer);
        } else if (docs.empty() || !state_.manual_pages) {
            line(answer, ImGui::GetStyleColorVec4(ImGuiCol_Text));
        }
    }
    if (!docs.empty()) {
        gap(8*s);
        strong(look_, "Documentos completos");
        for (auto i : docs)
            if (ImGui::Selectable(("  " + library_.books[i].title + "   →").c_str(), false, 0, {0,34*s})) open_document(i);
    }
    ImGui::EndChild();
    ImGui::EndChild();
}

void ChatView::open_document(size_t index) {
    if (!library_.open(index)) return;
    return_book_.clear();
    raw_ = false;
    reset_book_search();
    go_page(0);
}

void ChatView::reset_book_search() {
    searched_ = false;
    focus_find_ = true;
    find_.clear();
    submitted_question_.clear();
    matches_.clear();
    hit_ = 0;
}

void ChatView::search_book(bool literal) {
    submitted_question_ = clean(find_);
    if (submitted_question_.empty()) { reset_book_search(); return; }
    literal_ = literal;
    searched_ = true;
    const auto original = library_.current()->path;
    matches_ = library_.search(submitted_question_, literal);
    if (library_.current()->path != original) {
        if (return_book_.empty()) {
            return_book_ = original;
            return_page_ = page_;
        } else if (return_book_ == library_.current()->path) return_book_.clear();
        raw_ = false;
    }
    hit_ = 0;
    collapsed_ = false;
    answer_top_ = true;
    if (!matches_.empty()) go_page(matches_.front().page);
}

void ChatView::go_page(size_t index) {
    if (index >= library_.pages()) return;
    page_ = index;
    current_page_ = library_.page(page_);
    // RFC Editor files can start with a UTF-8 BOM and several print-layout blank lines.
    // Keep the original bytes in the volume, but do not render the BOM as a missing glyph.
    if (!page_ && current_page_.rfind("\xef\xbb\xbf", 0) == 0) current_page_.erase(0, 3);
    if (!page_) current_page_.erase(0, current_page_.find_first_not_of("\r\n\f"));
    formatted_page_ = library_.opening_fence(page_) + current_page_;
    reader_top_ = true;
}

void ChatView::draw_library() {
    const Ink c = ink(look_.light);
    const float s = look_.scale;
    gap(4*s);
    title("Biblioteca");
    line("Filtre por título ou pesquise no conteúdo de todos os documentos locais.", c.muted);
    if (focus_search_) { ImGui::SetKeyboardFocusHere(); focus_search_ = false; }
    const bool running = full_search_.valid();
    if (running && full_search_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        full_hits_ = full_search_.get();
        if (!cancel_search_) searched_text_ = running_text_;
    }
    ImGui::SetNextItemWidth(std::max(100*s, ImGui::GetContentRegionAvail().x-164*s));
    const bool submitted = ImGui::InputTextWithHint("##filter", "Filtrar por título ou digitar um termo para buscar nos textos",
                                                    &filter_, ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::IsItemEdited()) {
        searched_text_.clear();
        cancel_search_ = true;
    }
    ImGui::SameLine();
    if (full_search_.valid()) {
        if (manual_button("Cancelar busca", false, 156*s)) cancel_search_ = true;
        line("Pesquisando os textos locais…", c.muted);
    } else {
        ImGui::BeginDisabled(clean(filter_).empty());
        if ((manual_button("Buscar nos textos", true, 156*s) || submitted) && !clean(filter_).empty()) {
            cancel_search_ = false;
            running_text_ = clean(filter_);
            searched_text_.clear();
            // Work on a snapshot. The reader stays available, and a rescan cannot invalidate a result.
            full_search_ = std::async(std::launch::async, [books=library_.books, term=running_text_, stop=&cancel_search_] {
                manuals::Library search("", "");
                search.books = books;
                std::vector<std::string> hits;
                for (size_t i=0; i<books.size() && !stop->load(); ++i) {
                    if (search.open(i) && !search.find(term).empty()) hits.push_back(books[i].path);
                    search.close();
                }
                return hits;
            });
        }
        ImGui::EndDisabled();
    }
    if (!searched_text_.empty()) {
        ImGui::TextColored(c.accent, "%zu documentos com o termo no texto completo", full_hits_.size());
        ImGui::SameLine();
        if (ImGui::SmallButton("Limpar busca")) { filter_.clear(); searched_text_.clear(); }
    }
    for (const char *item : {"Todos", "RFC", "ECMA", "TypeScript", "Meus manuais"}) {
        const std::string key = std::string(item) == "Todos" ? "" : item;
        if (manual_button(item, category_ == key)) category_ = key;
        next_to(150*s);
    }
    if (manual_button("Atualizar")) {
        cancel_search_ = true;
        searched_text_.clear();
        library_.scan();
        filter_.clear();
        category_.clear();
    }
    ImGui::Separator();
    ImGui::BeginChild("##books", {0,0});
    size_t found = 0;
    for (auto i : library_.filter(searched_text_.empty() ? filter_ : "")) {
        const auto &book = library_.books[i];
        if (!searched_text_.empty() && std::find(full_hits_.begin(), full_hits_.end(), book.path) == full_hits_.end()) continue;
        if (!category_.empty() && category_ != book.group) continue;
        ++found;
        ImGui::PushID(static_cast<int>(i));
        const auto pos = ImGui::GetCursorPos();
        const bool clicked = ImGui::Selectable("##book", false, 0, {0,42*s});
        const auto after = ImGui::GetCursorPos();
        const float available = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPos({pos.x+10*s, pos.y+12*s});
        ImGui::PushClipRect(ImGui::GetCursorScreenPos(), {ImGui::GetCursorScreenPos().x+available-98*s,
                            ImGui::GetCursorScreenPos().y+24*s},true);
        strong(look_, book.title);
        ImGui::PopClipRect();
        ImGui::SetCursorPos({pos.x+available-77*s, pos.y+12*s});
        ImGui::TextColored(c.accent, "Abrir  →");
        ImGui::SetCursorPos(after);
        ImGui::Separator();
        ImGui::PopID();
        if (clicked) {
            open_document(i);
            if (library_.current() && !searched_text_.empty()) {
                find_ = searched_text_;
                search_book(true);
            }
        }
    }
    if (!found && !full_search_.valid()) {
        if (searched_text_.empty() && !filter_.empty())
            line("Nenhum título corresponde ao filtro. Use Buscar nos textos para pesquisar dentro dos documentos.", c.muted);
        else line("Nenhum documento encontrado. Confira o filtro ou importe um arquivo.", c.muted);
    }
    ImGui::EndChild();
}

void ChatView::draw_book_search() {
    const Ink c = ink(look_.light);
    const float s = look_.scale;
    const float w = ImGui::GetContentRegionAvail().x;
    const std::string hint = "Pergunte ou pesquise nas " + std::to_string(library_.pages()) + " páginas deste livro";
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F)) focus_find_ = true;
    if (focus_find_) { ImGui::SetKeyboardFocusHere(); focus_find_ = false; }
    ImGui::SetNextItemWidth(std::max(100*s, w-(w >= 560*s ? 316 : 120)*s));
    const bool enter = ImGui::InputTextWithHint("##find", hint.c_str(), &find_,
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    const bool exact = enter && ImGui::GetIO().KeyShift;
    ImGui::SameLine();
    ImGui::BeginDisabled(clean(find_).empty());
    const bool ask = manual_button("Pesquisar", true, 112*s);
    if (w >= 560*s) ImGui::SameLine();
    const bool literal = manual_button("Busca exata", false, 106*s);
    ImGui::SetItemTooltip("Buscar a expressão inteira no livro   ·   Shift+Enter");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (manual_button("Limpar", false, 74*s)) reset_book_search();
    else if (ask || enter || literal) search_book(literal || exact);
    if (!searched_) {
        ImGui::TextColored(c.muted, "Livro inteiro   ·   %zu páginas     /     Enter para pesquisar", library_.pages());
        return;
    }
    if (matches_.empty()) {
        line("Nenhum trecho encontrado para “" + submitted_question_ + "”. Tente termos do original.", c.muted);
        return;
    }

    const auto n = matches_.size();
    const auto select = [&](size_t index) {
        hit_ = index;
        answer_top_ = true;
        go_page(matches_[hit_].page);
    };
    ImGui::BeginDisabled(n < 2);
    if (manual_button("←##previous", false, 36*s, 30*s)) select((hit_+n-1)%n);
    ImGui::SameLine();
    if (manual_button("→##next", false, 36*s, 30*s)) select((hit_+1)%n);
    ImGui::EndDisabled();
    const auto &answer = matches_[hit_];
    std::string location = "Pág. " + std::to_string(answer.page+1);
    if (answer.last_page > answer.page) location += "–" + std::to_string(answer.last_page+1);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(c.accent, "%zu de %zu   ·   %s", hit_+1, n,
                       answer.summary ? "Resumo" : literal_ ? "Busca exata" : "Trecho");
    next_to(130*s);
    if (manual_button(location.c_str(), false, 0, 30*s)) select(hit_);
    ImGui::SetItemTooltip("Ir ao trecho no livro");
    if (w >= 780*s) {
        ImGui::SameLine(0, 16*s);
        ImGui::TextColored(c.muted, "%zu páginas pesquisadas", library_.pages());
    }
    if (literal_) return;
    next_to(114*s);
    if (manual_button(collapsed_ ? "Expandir" : "Recolher", false, 0, 30*s)) collapsed_ = !collapsed_;
    if (collapsed_) return;
    next_to(94*s);
    if (manual_button("Copiar", false, 0, 30*s)) ImGui::SetClipboardText(answer.text.c_str());

    const float measured = ImGui::CalcTextSize(answer.text.c_str(), nullptr, false, std::max(80*s,w-52*s)).y;
    const float max_height = std::clamp(ImGui::GetContentRegionAvail().y*.38f, 70*s, 180*s);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, c.tint);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14*s, 9*s});
    ImGui::BeginChild("##passage", {0, std::min(measured+(answer.summary ? 66 : 28)*s,max_height)}, ImGuiChildFlags_AlwaysUseWindowPadding);
    if (answer_top_) { ImGui::SetScrollY(0); answer_top_ = false; }
    if (answer.summary) {
        MarkdownStyle style{look_.large, look_.bold, look_.mono, ImGui::GetStyleColorVec4(ImGuiCol_Text),
                            c.muted, c.accent, c.surface, c.border, c.surface, c.accent, s};
        draw_markdown(answer.text, style, -1, copied_);
    } else line(answer.text, ImGui::GetStyleColorVec4(ImGuiCol_Text));
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void ChatView::draw_document() {
    const Ink c = ink(look_.light);
    const float s = look_.scale;
    const auto &book = *library_.current();
    if (manual_button(return_book_.empty() ? "← Voltar" : "← Livro inicial")) {
        if (!return_book_.empty()) {
            for (size_t i = 0; i < library_.books.size(); ++i) {
                if (library_.books[i].path != return_book_) continue;
                open_document(i);
                go_page(return_page_);
                return;
            }
        }
        library_.close();
        current_page_.clear();
        return;
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    const bool formatted = book.group != "RFC" && (book.group != "Meus manuais" || manuals::fold(book.source).find(".txt") == std::string::npos);
    if (formatted) {
        if (manual_button(raw_ ? "Formatar" : "Texto puro")) raw_ = !raw_;
        ImGui::SameLine();
    }
    ImGui::AlignTextToFramePadding();
    strong(look_, book.title);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",book.source.c_str());
    const float w = ImGui::GetContentRegionAvail().x;
    draw_book_search();
    if (&book != library_.current()) return;  // rebuild the header for the new volume
    const float footer = (w < 400*s ? 150.f : w < 730*s ? 100.f : 52.f)*s;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, c.surface);
    ImGui::BeginChild("##page", {0,std::max(90*s,ImGui::GetContentRegionAvail().y-footer)}, ImGuiChildFlags_Borders);
    const bool reveal = reader_top_;
    if (reader_top_) { ImGui::SetScrollY(0); reader_top_ = false; }
    size_t anchor = std::string::npos;
    if (hit_ < matches_.size() && page_ == matches_[hit_].page) {
        const auto removed = library_.page(page_).size() - current_page_.size();
        anchor = matches_[hit_].offset > removed ? matches_[hit_].offset-removed : 0;
    }
    const float inset = std::max(6*s,(ImGui::GetContentRegionAvail().x-775*s)*.5f);
    ImGui::Indent(inset);
    ImGui::Spacing();
    if (!raw_ && formatted) {
        MarkdownStyle style{look_.large, look_.bold, look_.mono, ImGui::GetStyleColorVec4(ImGuiCol_Text),
                            c.muted, c.accent, c.surface, c.border, c.tint, c.accent, s};
        if (anchor != std::string::npos) {
            style.anchor = anchor + formatted_page_.size() - current_page_.size();
            style.reveal = reveal;
        }
        draw_markdown(formatted_page_, style, static_cast<int>(page_), copied_);
    } else {
        if (look_.mono) ImGui::PushFont(look_.mono);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+ImGui::GetContentRegionAvail().x-inset);
        if (anchor < current_page_.size()) {
            const auto before = current_page_.rfind('\n', anchor);
            const auto start = before == std::string::npos ? 0 : before+1;
            const auto end = std::min(current_page_.size(), current_page_.find('\n', anchor));
            if (start) ImGui::TextUnformatted(current_page_.data(), current_page_.data()+start);
            if (reveal) ImGui::SetScrollFromPosY(ImGui::GetCursorPosY() - ImGui::GetScrollY(), .15f);
            ImGui::PushStyleColor(ImGuiCol_Text, c.accent);
            ImGui::TextUnformatted(current_page_.data()+start, current_page_.data()+end);
            ImGui::PopStyleColor();
            if (end < current_page_.size()) ImGui::TextUnformatted(current_page_.data()+end+1);
        } else ImGui::TextUnformatted(current_page_.data(), current_page_.data()+current_page_.size());
        ImGui::PopTextWrapPos();
        if (look_.mono) ImGui::PopFont();
    }
    ImGui::Unindent(inset);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::BeginDisabled(page_ == 0);
    if (manual_button("← Anterior")) go_page(page_-1);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(68*s);
    char number[12];
    std::snprintf(number, sizeof(number), "%u", static_cast<unsigned>(page_ + 1));
    if (ImGui::InputText("##page-no", number, sizeof(number), ImGuiInputTextFlags_EnterReturnsTrue |
                          ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll)) {
        const auto target = std::strtoul(number, nullptr, 10);
        if (target && target <= library_.pages()) go_page(target - 1);
    }
    ImGui::SetItemTooltip("Digite a página e pressione Enter");
    ImGui::SameLine();
    ImGui::TextColored(c.muted, "de %zu", library_.pages());
    ImGui::SameLine();
    ImGui::BeginDisabled(page_+1 >= library_.pages());
    if (manual_button("Próxima →")) go_page(page_+1);
    ImGui::EndDisabled();
    if (w >= 730*s) ImGui::SameLine();
    manual_copy("Copiar página", "page-copy", current_page_);
    next_to(115*s);
    manual_copy("Fonte", "source", book.source);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", book.source.c_str());
    if (state_.info.continuation) {
        next_to(148*s);
        if (manual_button("Levar ao chat")) {
            if (session_.attach_manual(book, page_)) session_.close_manual();
            else library_.error = "Não foi possível abrir o documento para perguntas.";
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Abrir o chat com o livro inteiro vinculado.");
    }
}
