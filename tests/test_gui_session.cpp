// The desktop window's Manual mode without a window (gui/session.cpp and
// gui/args.cpp, no Dear ImGui or GLFW): it opens from the first
// screen or a loaded Kimi, answers local queries and goes back. The
// command line takes --manual. Nothing here runs a command.
#include <algorithm>
#include <set>
#include <map>
#include <sstream>
#include <chrono>
#include <filesystem>
#include <fstream>
#include "library.h"
#include <cstdio>
#include <thread>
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

bool ready(const ChatSession &s) {
    for (int i = 0; i < 3000; ++i) {
        auto phase = state(s).phase;
        if (phase == Phase::Ready) return true;
        if (phase != Phase::Opening && phase != Phase::Busy) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

void kimi_manuals(const char *model, const char *catalogue) {
    SessionOptions options;
    if (catalogue) options.manuais = catalogue;
    options.threads = 2;
    ChatSession s(options, nullptr);
    s.open(model);
    if (!ready(s)) {
        check(false, "opening Kimi");
        return;
    }
    check(state(s).info.continuation && state(s).manual_pages > 0, "Kimi has a catalogue");
    s.open_manual();
    check(state(s).manual, "direct reference mode");
    const auto query = [&](const char *question, const char *answer) {
        check(s.send(question), "accepts a lookup");
        const auto st = state(s);
        check(st.phase == Phase::Ready && !st.entries.empty() && st.entries.back().text.find(answer) != std::string::npos,
              question);
        check(st.info.generated == 0, "no inference for manual queries");
    };
    query("Quando usar crase?", "Fui à feira");
    query("HTTP/3", "RFC 9114");
    query("git status", "git-status");
    query("PostgreSQL SELECT", "PostgreSQL");
    query("zzzzzzzzzzzz", "Não encontrei");
    const auto cmds = manuals::parse_commands(state(s).entries[5].text);
    check(cmds.examples.size() == 3 && cmds.examples[0].command == "git status" &&
          cmds.examples[1].command == "git status -v" && cmds.examples[2].command == "git status -vv" &&
          !cmds.examples[0].description.empty() && cmds.source == "tldr-pages", "copy only the Git command");
    s.close_manual();
    check(state(s).entries.empty() && state(s).phase == Phase::Ready, "return to Kimi without closing");
    query("git status", "git status -vv");
    query("zzzzzzzzzzzz", "Não encontrei");
    manuals::Library docs;
    docs.scan();
    if (!docs.filter("ts-content-mappers").empty()) {
        const auto handbook = docs.filter("ts-handbook-v2");
        if (!handbook.empty() && docs.open(handbook.front())) {
            s.open_manual();
            check(s.attach_manual(*docs.current(), 89), "attach Handbook on page 90");
            s.close_manual();
            query("Qual a utilidade dos mappers?", "TypeScript virtual");
            check(state(s).source_title == "TypeScript · Content Mappers" && state(s).linked_page == 89 &&
                  state(s).linked_path == docs.current()->path, "related source and original page");
            query("Como configurar?", "@vue/content-mapper");
            s.restore_manual();
            check(state(s).source_path == docs.current()->path && state(s).source_page == 89, "return to original");
            query("Qual a finalidade dos tipos mapeados?", "keyof");
            check(state(s).source_path == docs.current()->path, "mapped types stay in Handbook");
            s.detach_manual();
        }
        query("Como funciona os content mappers?", "TypeScript virtual");
        check(!state(s).source_path.empty() && !s.continue_text("ignored"), "cannot continue a document");
        query("Como configurar?", "@vue/content-mapper");
        query("Qual a capital do Chile?", "Não encontrei");
        s.detach_manual();
        check(state(s).source_path.empty(), "detach source");
        query("HTTP/3", "RFC 9114");
    }
    s.reset();
    check(s.continue_text(catalogue ? "Quando usar crase?" : "The FitnessGram Pacer Test"), "send after lookup");
    s.open_manual();
    check(!state(s).manual, "cannot switch during generation");
    if (!ready(s)) {
        check(false, "continuation finished");
        return;
    }
    const auto result = state(s);
    check(result.error.empty() && result.info.generated > 0, "continuation works");
    if (catalogue)
        check(result.entries.size() >= 3 && result.entries[1].role == Role::Notice &&
              result.entries[1].text.find("pt-br-crase") != std::string::npos, "explicit manual used as context");
    s.open_manual();
    check(state(s).entries.size() == 10, "retains manual entries");
    s.reset();
    check(state(s).manual && state(s).entries.empty(), "reset only current mode");
    s.close_manual();
    check(state(s).entries.size() == result.entries.size(), "retains continuation entries");
}

// Exercise the GUI dispatch path with real weights, installed volumes and
// independently checked quotations. Do not count continuations as answers.
void question_suite(const char *model, bool repeat) {
    using Clock = std::chrono::steady_clock;
    SessionOptions options;
    options.threads = 2;
    ChatSession s(options, nullptr);
    s.open(model);
    if (!ready(s) || !state(s).info.continuation) { check(false, "Kimi session"); return; }
    manuals::Library library;
    library.scan();
    std::vector<size_t> volumes;
    for (size_t i = 0; i < library.books.size(); ++i)
        if (!library.books[i].imported) volumes.push_back(i);
    if (volumes.size() < 70) { check(false, "install manuais/biblioteca before testing"); return; }
    std::vector<double> times;
    size_t summaries = 0, extracts = 0, misses = 0, generated = 0, covered = 0;
    auto ask = [&](const std::string &q, const std::string &expected, const std::string &evidence) {
        const auto start = Clock::now();
        if (!s.send(q)) { check(false, q.c_str()); return; }
        const auto st = state(s);
        times.push_back(std::chrono::duration<double,std::milli>(Clock::now()-start).count());
        if (st.phase != Phase::Ready || st.info.generated != 0) { ++generated; check(false, "unsafe dispatch"); return; }
        const auto &reply = st.entries.back().text;
        bool ok = st.entries.back().role == Role::Assistant && st.source_path == library.current()->path;
        const auto page = library.page(st.source_page);
        if (expected.empty()) {
            ok = ok && reply.rfind("Não encontrei", 0) == 0;
            if (ok) ++misses;
        } else {
            ok = ok && reply.find("pág. " + std::to_string(st.source_page + 1)) != std::string::npos;
            if (evidence.empty()) {
                const std::string prefix = "Trecho do manual\n\n";
                const auto pos = reply.rfind("\n\nFonte");
                const auto quote = reply.substr(std::min(prefix.size(),reply.size()), pos - prefix.size());
                ok = ok && reply.rfind(prefix, 0) == 0 && pos != std::string::npos &&
                     page.find(quote) != std::string::npos;
                std::istringstream keys(expected);
                for (std::string word; keys >> word;) ok = ok && manuals::fold(quote).find(word) != std::string::npos;
                if (ok) ++extracts;
            } else {
                ok = ok && reply.find(expected) != std::string::npos && page.find(evidence) != std::string::npos;
                if (ok) ++summaries;
            }
        }
        if (!ok && failures < 8) std::fprintf(stderr, "%s | %s | %.160s\n", library.current()->title.c_str(), q.c_str(), reply.c_str());
        if (!ok) ++failures;
    };
    auto attach = [&](size_t p) {
        s.reset();
        s.open_manual();
        check(s.attach_manual(*library.current(), p), "attach document");
        s.close_manual();
    };
    auto found = library.filter("ts-content-mappers");
    if (found.empty() || !library.open(found.front())) { check(false, "TypeScript content mappers"); return; }
    if (repeat) {
        for (size_t batch = 0; batch < 100; ++batch) {
            if (batch % 2) attach(batch % library.pages());
            else s.reset();
            for (int j = 0; j < 100; ++j)
                ask("Como funciona os content mappers?", "TypeScript virtual", "equivalent TypeScript code");
        }
        std::sort(times.begin(), times.end());
        check(times.size() == 10000 && summaries == 10000 && !generated, "repeat screenshot");
        if (!times.empty()) std::printf("repeats=%zu correct=%zu generated=%zu p95=%.3fms\n",
            times.size(), summaries, generated, times[(times.size()*95-1)/100]);
        return;
    }
    for (size_t i = 0; i < 100; ++i) {
        if (i % 2) attach(i % library.pages());
        else s.reset();
        ask("Como funciona os content mappers?", "TypeScript virtual", "equivalent TypeScript code");
        ask("Como funcionam os content mappers?", "mapa de posições", "equivalent TypeScript code");
        ask("O que é um content mapper?", "verifica os tipos", "equivalent TypeScript code");
        ask("E como configurar?", "tsconfig.json", "installed as a dependency");
        ask("Qual é o protocolo?", "JSON-RPC", "child process");
        ask("E o transform?", "diretivas", "diagnostic directives");
        ask("Para que serve outputExtensions?", "Component.d.ts", "Component.d.ts");
        ask("O que são span mappings?", "intervalo", "correlate spans");
        ask("Como funciona o arquivo virtual?", "extensão", "diagnostic directives");
        ask("CONTENTMAPPERS", "renomeá-la", "equivalent TypeScript code");
    }
    std::sort(volumes.begin(), volumes.end(), [&](size_t a, size_t b) {
        return std::filesystem::file_size(std::filesystem::u8path(library.books[a].path)) <
               std::filesystem::file_size(std::filesystem::u8path(library.books[b].path));
    });
    std::set<std::string> seen;
    size_t left = 8000, negative = 1000, remaining = volumes.size();
    for (size_t i : volumes) {
        if (!library.open(i)) { check(false, "open volume"); return; }
        attach(0);
        const size_t target = left / remaining;
        size_t count = 0;
        // Sample three terms from a single line, spread across the volume.
        for (size_t step = 0; step < library.pages() && count < target; ++step) {
            const size_t p = step * library.pages() / std::min(target,library.pages());
            if (p >= library.pages()) break;
            std::istringstream lines(library.page(p));
            for (std::string line; count < target && std::getline(lines, line);) {
                if (line.size() < 35 || line.size() > 620) continue;
                auto norm = manuals::fold(line);
                for (auto &ch : norm) if (ch < 'a' || ch > 'z') ch = ' ';
                std::istringstream words(norm);
                std::set<std::string> keys;
                for (std::string key; words >> key;) if (key.size() >= 5) keys.insert(key);
                if (keys.size() < 3) continue;
                const auto terms = *keys.begin() + " " + *std::next(keys.begin()) + " " + *keys.rbegin();
                if (!seen.insert(terms).second) continue;
                ask("Onde o manual fala de " + terms + "?", terms, "");
                ++count;
                if (negative && seen.size() % 8 == 0) {
                    ask("O que diz sobre " + terms + " em patinação artística?", "", "");
                    --negative;
                }
                if (library.pages() >= target && step + 1 < target && count >= step + 1) break;
            }
        }
        if (count) ++covered;
        left -= count;
        --remaining;
    }
    std::sort(times.begin(), times.end());
    check(times.size() == 10000 && extracts == 8000 && summaries == 1000 && misses == 1000 &&
          !generated && covered == volumes.size(), "10k acceptance");
    if (!times.empty()) std::printf("queries=%zu summaries=%zu/1000 quotes=%zu/8000 misses=%zu/1000 generated=%zu "
        "volumes=%zu median=%.3fms p95=%.3fms max=%.3fms\n", times.size(), summaries, extracts, misses, generated,
        covered, times[times.size()/2], times[(times.size()*95-1)/100], times.back());
}

// 1,000 reproducible GUI conversations, ten real submissions each. The
// source, evidence and required concepts are independent of the router.
void related_suite(const char *model) {
    using Clock = std::chrono::steady_clock;
    SessionOptions options;
    options.threads = 2;
    ChatSession s(options, nullptr);
    s.open(model);
    if (!ready(s) || !state(s).info.continuation) { check(false, "open Kimi"); return; }

    manuals::Library docs;
    docs.scan();
    std::vector<size_t> starts;
    std::map<std::string, std::vector<std::string>> pages;
    std::map<std::string, std::string> paths;
    for (size_t i = 0; i < docs.books.size(); ++i) {
        const auto &b = docs.books[i];
        if (b.imported || b.group != "TypeScript") continue;
        const auto name = std::filesystem::u8path(b.path).stem().u8string();
        if (!docs.open(i)) { check(false, "load test volume"); return; }
        paths[name] = b.path;
        if (name != "ts-content-mappers") starts.push_back(i);
        for (size_t j = 0; j < docs.pages(); ++j) pages[b.path].push_back(docs.page(j));
    }
    if (starts.size() < 14 || !paths.count("ts-handbook-v2") || !paths.count("ts-tsconfig-reference") ||
        !paths.count("ts-content-mappers")) { check(false, "install complete TypeScript collection"); return; }

    const auto first = std::find_if(starts.begin(), starts.end(), [&](size_t idx) {
        return docs.books[idx].path == paths.at("ts-handbook-v2");
    });
    std::rotate(starts.begin(), first, starts.end());
    struct Probe {
        const char *name, *volume, *expected_text, *evidence;
        std::vector<std::string> prompts;
    };
    const char *mapper = "ts-content-mappers", *handbook = "ts-handbook-v2";
    const Probe cases[] = {
        {"intro", mapper, "TypeScript virtual", "equivalent TypeScript code",
         {"Qual a utilidade dos mappers?", "Para que servem os content mappers?", "Qual é a função de um mapper?",
          "Como funcionam os mapeadores de conteúdo?", "O que é um content mapper?", "Por que usar mappers?",
          "Quais são as vantagens dos mappers?", "Me explica os content mappers do TypeScript?",
          "Pra que serve um mapeador de conteúdo?", "Como os mappers funcionam no TypeScript?"}},
        {"config", mapper, "@vue/content-mapper", "installed as a dependency",
         {"Como configurar?", "E como configuro isso?", "Como faço para configurar o mapper?",
          "Como instalar o content mapper?", "E a configuração no tsconfig.json?", "Como configurar isso no Vue?"}},
        {"protocol", mapper, "JSON-RPC", "child process",
         {"Qual é o protocolo?", "Como ele se comunica com o TypeScript?", "Qual protocolo ele usa?",
          "Como funciona a comunicação?", "O que é STDIO?", "Como funciona o JSON-RPC?"}},
        {"transform", mapper, "diretivas", "diagnostic directives",
         {"O que faz o transform?", "E o arquivo virtual?", "Como funciona a transformação?",
          "O que o transform retorna?", "Como funcionam os arquivos virtuais?", "O que é um arquivo virtual?"}},
        {"positions", mapper, "intervalo", "correlate spans",
         {"O que são span mappings?", "Como funciona o mapa de posições?", "O que é um span mapping?",
          "E o mapeamento de posições?", "Qual a utilidade dos span mappings?"}},
        {"output", mapper, "Component.d.ts", "Component.d.ts",
         {"E o outputExtensions?", "Para que servem as extensões de saída?", "Como funciona output extensions?",
          "Qual a função de outputExtensions?", "Para que serve a opção outputExtensions?"}},
        {"miss", "", "", "",
         {"Qual a capital da Argentina?", "Como configurar mappers em patinação artística?",
          "Quem ganhou a copa de futebol?", "Qual o protocolo de entrega de pizza?",
          "Como funciona o mapper de vulcões?", "Qual a cotação de moedas?",
          "O que são tipos mapeados de jardinagem?", "Como configurar o tsconfig.json para aquários?"}},
        {"mapped", handbook, "keyof", "A mapped type is a generic type",
         {"Qual a utilidade dos tipos mapeados?", "O que são mapped types?", "Como usar um tipo mapeado?",
          "Como funcionam os mapped types?", "Explique os tipos mapeados.", "O que faz um mapped type?"}},
        {"generics", handbook, "identidade", "variety of types",
         {"O que são genéricos?", "E os generics?", "Como usar tipos genéricos no TypeScript?",
          "Para que servem as funções genéricas?", "Me explique os tipos genericos."}},
        {"strict", "ts-tsconfig-reference", "verificações", "flag enables a wide range of type checking behavior",
         {"Como funciona o modo strict?", "Qual a finalidade de strict?", "O que é a opção strict do TypeScript?",
          "Para que serve o modo strict?", "Quais as vantagens do modo strict?", "Como funciona strict no tsconfig.json?"}}
    };
    const std::string prefixes[] = {"", "Por favor, ", "Me diga, ", "Pode explicar? ", "Quero saber: "};
    std::set<std::string> distinct;
    std::vector<double> times;
    size_t passed[10]{}, restored = 0, generated = 0;
    for (size_t i = 0; i < 1000; ++i) {
        const auto &origin = docs.books[starts[i % starts.size()]];
        const auto count = pages.at(origin.path).size();
        size_t start = (i * 37 + i / starts.size()) % count;
        if (origin.path == paths.at(handbook) && i < starts.size()) start = 89;
        s.reset();
        s.open_manual();
        if (!s.attach_manual(origin, start)) { check(false, "attach origin"); return; }
        s.close_manual();
        for (size_t j = 0; j < 10; ++j) {
            const auto &probe = cases[j];
            const auto &prompts = probe.prompts;
            const std::string q = prefixes[(i / prompts.size() + j) % 5] + prompts[(i + j * 3) % prompts.size()];
            distinct.insert(q);
            const auto before = state(s);
            const auto t = Clock::now();
            const bool sent = s.send(q);
            const auto after = state(s);
            times.push_back(std::chrono::duration<double,std::milli>(Clock::now()-t).count());
            if (after.info.generated || after.phase != Phase::Ready) ++generated;
            const auto reply = after.entries.empty() ? std::string() : after.entries.back().text;
            bool ok = sent && after.entries.size() == before.entries.size()+2 && after.linked_path == origin.path &&
                      after.entries.back().role == Role::Assistant;
            if (!*probe.volume) {
                ok = ok && reply.rfind("Não encontrei",0) == 0 && before.source_path == after.source_path &&
                     before.source_page == after.source_page && before.source_question == after.source_question;
            } else {
                const auto &path = paths.at(probe.volume);
                const auto &book = pages.at(path);
                ok = ok && after.source_path == path && after.source_question == q && after.source_page < book.size() &&
                     book[after.source_page].find(probe.evidence) != std::string::npos &&
                     reply.find(probe.expected_text) != std::string::npos &&
                     reply.find("pág. " + std::to_string(after.source_page+1)) != std::string::npos;
            }
            if (ok) ++passed[j];
            else if (i < 5) std::fprintf(stderr, "%s: %s -> %s | %.70s\n", probe.name, q.c_str(),
                                         after.source_title.c_str(), reply.c_str());
            if (j == 6) {
                s.restore_manual();
                const auto back = state(s);
                if (back.source_path == origin.path && back.source_page == start && back.entries.size() == after.entries.size())
                    ++restored;
            }
        }
    }
    size_t total = 0;
    for (size_t j = 0; j < 10; ++j) {
        std::printf("%s=%zu/1000\n", cases[j].name, passed[j]);
        total += passed[j];
    }
    std::sort(times.begin(), times.end());
    std::printf("queries=%zu passed=%zu distinct_prompts=%zu origins=%zu restored=%zu/1000 generated=%zu "
                "median=%.3fms p95=%.3fms max=%.3fms\n", times.size(), total, distinct.size(), starts.size(),
                restored, generated, times[4999], times[9499], times.back());
    check(total == 10000 && restored == 1000 && !generated, "related volume acceptance");
}

void library_tests(const char *folder, const char *tmp) {
    using Clock = std::chrono::steady_clock;
    const auto elapsed = [](Clock::time_point start) {
        return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    };
    const std::string root = std::string(tmp) + "/";
    // An on-demand filter may discard a candidate only while the source
    // is unchanged. A stale miss must not suppress an updated chapter.
    {
        const auto dir = std::filesystem::u8path(root + "updates");
        std::filesystem::create_directories(dir);
        const auto chapter = dir / "b.smdoc";
        std::ofstream(dir / "a.smdoc") << "SMDOC1\tTypeScript\tA\toriginal\nVoltar ao início.";
        const auto write_chapter = [&](const char *body) {
            std::ofstream(chapter) << "SMDOC1\tTypeScript\tB\tother\n" << body;
        };
        write_chapter("Código de demonstração.");
        manuals::Library changing(dir.u8string(), "");
        changing.scan();
        check(changing.open(0) && changing.search("abacateiro").empty() &&
              changing.search("abacateiro").empty(), "cold and warm miss");
        const auto stamp = std::filesystem::last_write_time(chapter);
        write_chapter("A palavra esperada é abacateiro.");
        std::filesystem::last_write_time(chapter, stamp + std::chrono::seconds(5));
        check(changing.search("abacateiro", true).empty(), "exact lookup stays local");
        check(changing.answer("abacateiro").text == "A palavra esperada é abacateiro." &&
              changing.current() && changing.current()->title == "B", "updated volume after cached miss");
        check(changing.open(0) && !changing.search("abacateiro").empty(), "warm lookup in updated book");
    }
    manuals::Library library(folder, root + "personal");
    auto start = Clock::now();
    library.scan();
    const double scan = elapsed(start);
    check(library.loaded_bytes() == 0 && library.current() == nullptr, "metadata only");
    size_t total = 0, pages = 0;
    std::vector<double> times;
    for (size_t i = 0; i < library.books.size(); ++i) {
        start = Clock::now();
        bool ok = library.open(i);
        times.push_back(elapsed(start));
        check(ok, library.books[i].title.c_str());
        if (!ok) continue;
        std::ifstream file(std::filesystem::u8path(library.books[i].path), std::ios::binary);
        std::string header, actual;
        std::getline(file, header);
        const std::string expected((std::istreambuf_iterator<char>(file)), {});
        for (size_t p = 0; p < library.pages(); ++p) {
            const auto page = library.page(p);
            check(!page.empty() && page.size() <= 2400 && complete_utf8(page) == page.size(), "complete UTF-8 page");
            actual += page;
        }
        check(expected == actual && library.page(library.pages()).empty(), "all pages in order");
        total += actual.size();
        pages += library.pages();
        library.close();
        check(!library.loaded_bytes() && !library.pages(), "release when closed");
    }
    if (std::filesystem::exists(std::filesystem::u8path(folder) / "index.tsv")) {
        check(times.size() >= 70, "all built-in volumes indexed");
        for (const auto &term : {"rfc9110", "rfc9111", "rfc9112", "rfc9113", "rfc9114", "ecma262", "ecma402", "ts-handbook-v2"})
            check(!library.filter(term).empty(), term);
    }
    if (!times.empty()) {
        std::sort(times.begin(), times.end());
        std::printf("%zu books, %zu bytes, %zu pages, scan %.2f ms, open p95 %.2f ms, max %.2f ms\n",
                    times.size(), total, pages, scan, times[(times.size()*95-1)/100], times.back());
        auto found = library.filter("ecma262");
        if (!found.empty() && library.open(found.front())) {
            times.clear();
            for (int i = 0; i < 100; ++i) {
                start = Clock::now();
                auto hits = library.find(i % 2 ? "Promise" : "Array.prototype.map");
                times.push_back(elapsed(start));
                check(!hits.empty(), "ECMA has the full body");
            }
            std::sort(times.begin(), times.end());
            std::printf("ECMA-262 search p95 %.2f ms\n", times[94]);
        }
    }
    const auto handbook = library.filter("ts-handbook-v2");
    if (!handbook.empty() && library.open(handbook.front())) {
        const auto generic = library.search("Como funcionam os genéricos no TypeScript?");
        check(generic.size() > 3 && generic.front().summary && generic.front().page > library.pages()/2 &&
              library.page(generic.front().page).find("variety of types") != std::string::npos, "handbook later chapter");
        const auto interfaces = library.answer("Como usar interfaces?");
        check(interfaces.summary && interfaces.page < library.pages()/2 &&
              library.page(interfaces.page).find("interface declaration") != std::string::npos, "return to earlier chapter");
        const auto original = library.current()->path;
        check(library.search("mappers", true).empty() && library.current()->path == original, "exact stays local");
        check(library.search("Qual a utilidade dos mappers de patinação?").empty() &&
              library.current()->path == original, "no source change on miss");
        for (const auto *question : {"Qual a utilidade dos mappers?", "Para que servem os mappers?",
                                     "Qual a finalidade de um mapper?", "O que é um content mapper?"}) {
            check(library.open(handbook.front()), "reset handbook");
            const auto cross = library.search(question);
            check(!cross.empty() && cross.front().summary &&
                  library.current()->title == "TypeScript · Content Mappers" &&
                  library.page(cross.front().page).find("equivalent TypeScript code") != std::string::npos,
                  question);
        }
        check(library.open(handbook.front()), "restore handbook");
        const auto all = library.search("generics", true);
        check(all.size() == library.find("generics").size() && all.size() > 3, "every literal match page");
    }
    const auto count = library.books.size();
    const auto path = root + "Recepção.MD";
    check(library.import_file(path) && library.pages() >= 3, "convert Markdown");
    check(library.import_file(path) && library.books.size() == count + 1, "deduplicate");
    manuals::Library next(folder, root + "personal");
    next.scan();
    const auto found = next.filter("RECEPCAO");
    if (found.empty() || !next.open(found.front())) { check(false, "persisted"); return; }
    check(next.find("EXEMPLO DE ACAO").size() == 1, "phrase across a page boundary");
    check(next.find("ultimo") == std::vector<size_t>{next.pages()-1}, "last page");
    check(next.import_file(root+"texto.txt") && next.page(0) == "Olá, Brasil!", "convert TXT");
    check(next.answer("O que diz sobre o Brasil?").text == "Olá, Brasil!", "literal TXT answer");
    check(next.answer("Onde fica Paris?").text.empty(), "absent answer");
    check(next.answer("Qual a utilidade dos mappers?").text.empty() && next.current()->imported, "import isolated");
    const auto split = root + "split.md";
    {
        std::ofstream out(std::filesystem::u8path(split), std::ios::binary);
        out << "```ts\n";
        for (int j = 0; j < 110; ++j) out << "const example = 123456;\n";
        out << "```\nTexto depois do código.\n";
    }
    check(next.import_file(split) && next.pages() == 2 && next.opening_fence(0).empty() &&
          next.opening_fence(1) == "```ts\n" && next.page(1).find("const") == 0, "continued code block");
    const auto book = root + "inteiro.md";
    {
        std::ofstream out(std::filesystem::u8path(book), std::ios::binary);
        out << "# Meteorologia\nVeja precipitação na seção final.\n"
            << std::string(2300, 'x') << "\nA condensação se inicia\n"
            << "quando a temperatura atinge o ponto de orvalho.\n"
            << std::string(2320, 'y') << "\n"
            << "Precipitação é a queda de água da atmosfera.\n"
            << std::string(2900, 'z') << " telescópio espacial " << std::string(200, 'z');
    }
    check(next.import_file(book) && next.pages() >= 4, "multi-page book");
    check(next.page(0).find("condensação") != std::string::npos &&
          next.page(1).find("temperatura") != std::string::npos &&
          next.page(2).find("queda de água") != std::string::npos, "test fixture page boundaries");
    const auto results = next.search("O que é precipitação?");
    check(results.size() >= 2 && results.front().page >= 2 && results.front().text.find("queda de água") != std::string::npos
          && results.back().page == 0, "prefer late definition over opening mention");
    const auto cross = next.answer("condensação temperatura");
    check(cross.page == 0 && cross.last_page == 1 && cross.text.find("temperatura") != std::string::npos,
          "question spans pages");
    const auto exact = next.search("SE INICIA quando", true);
    check(exact.size() == 1 && exact.front().page == 0 && exact.front().last_page == 1, "phrase spanning pages");
    check(next.answer("telescopio espacial").page == next.pages()-1, "long line in last page");
    check(next.search("Quem descobriu plutão?").empty(), "no unrelated result");
    check(next.import_file(root+"texto.txt"), "restore TXT selection");
    for (const char *bad : {"bin.txt","bin.md","vazio.md","bad.exe","grande.txt"})
        check(!next.import_file(root+bad), bad);
    check(next.page(0) == "Olá, Brasil!", "failed import preserves selection");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc == 3 && !std::strcmp(argv[1], "--related")) {
        related_suite(argv[2]);
        return failures ? 1 : 0;
    }
    if (argc == 3 && (!std::strcmp(argv[1], "--questions") || !std::strcmp(argv[1], "--repeat"))) {
        question_suite(argv[2], !std::strcmp(argv[1], "--repeat"));
        return failures ? 1 : 0;
    }
    if (argc == 4 && !std::strcmp(argv[1], "--library")) {
        library_tests(argv[2], argv[3]);
        return failures ? 1 : 0;
    }
    if ((argc == 3 || argc == 4) && !std::strcmp(argv[1], "--kimi")) {
        kimi_manuals(argv[2], argc == 4 ? argv[3] : nullptr);
        return failures ? 1 : 0;
    }
    if (argc == 3 && !std::strcmp(argv[1], "--rfc")) {
        SessionOptions options;
        options.manuais = argv[2];
        ChatSession session(options, nullptr);
        session.open_manual();
        check(state(session).rfc, "RFC guide without a model");
        check(session.send("Como funciona o HTTP/3?"), "accepts a protocol");
        check(state(session).entries.back().text.find("RFC 9114") != std::string::npos, "RFC by protocol");
        check(session.send("RFC 999999"), "unknown RFC");
        check(state(session).entries.back().text.find("Não encontrei") != std::string::npos, "no command fallback");
        session.close_manual();
        check(!state(session).rfc, "leaves the RFC guide");
    }
    if (argc == 2) {
        SessionOptions options;
        options.manuais = argv[1];
        ChatSession session(options, nullptr);
        session.open_manual();
        check(state(session).portuguese, "Portuguese reference without a model");
        check(session.send("Quando usar crase?"), "accepts a Portuguese question");
        check(state(session).entries.back().text.find("Fui à feira") != std::string::npos, "verbatim paragraph");
        check(session.send("git status"), "unknown subject");
        check(state(session).entries.back().text.find("Não encontrei") != std::string::npos, "no command fallback");
        session.close_manual();
        check(!state(session).portuguese, "leaves the guide");
    }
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
