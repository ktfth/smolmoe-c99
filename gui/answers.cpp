// Local questions never enter the generation queue. A summary requires
// both its named built-in volume and its supporting passage.
#include "library.h"

#include <algorithm>
#include <filesystem>
#include <sstream>
#include <utility>

namespace manuals {
namespace {

struct Note {
    const char *volume, *topics, *anchor, *summary;
};

constexpr const char *mappers = "ts-content-mappers";
constexpr Note notes[] = {
    {mappers, "content mapper|content mappers|contentmappers|mapeadores de conteudo|mapper|mappers|mapeador de conteudo",
     "Content mappers allow TypeScript to understand these specialized file types",
     "Um content mapper permite que o TypeScript analise arquivos como os componentes `.vue`.\n\n"
     "Ele transforma o conteúdo em um arquivo TypeScript virtual. O compilador verifica os tipos nesse arquivo "
     "e usa um mapa de posições para mostrar os erros no trecho correspondente do original.\n\n"
     "Por exemplo, no editor você pode ir à definição de uma variável ou renomeá-la diretamente no `.vue`."},
    {mappers, "configurar|configuracao|configuro|instalar|tsconfig json|vue",
     "To start using content mappers",
     "Instale o mapper como dependência. No `tsconfig.json`, coloque `contentMappers` na raiz, "
     "ao lado de `compilerOptions`. Cada entrada indica o pacote e as extensões que ele atende.\n\n"
     "Exemplo do manual para Vue\n```json\n{\n  \"contentMappers\": [\n    { \"package\": \"@vue/content-mapper\", \"extensions\": [\".vue\"] }\n  ]\n}\n```"},
    {mappers, "protocolo|comunicacao|comunica|json rpc|stdio|processo",
     "A content mapper is a child process spawned by the TypeScript compiler",
     "O compilador inicia o mapper como um processo filho. Eles trocam mensagens JSON-RPC pela entrada e saída padrão (STDIO)."},
    {mappers, "transform|transformacao|arquivo virtual|arquivos virtuais",
     "The content mapper should then respond with information about",
     "Na resposta a `transform`, o mapper devolve o conteúdo virtual, a extensão (como `.ts` ou `.tsx`), "
     "o mapa de posições entre os dois arquivos e as diretivas de diagnóstico."},
    {mappers, "span mappings|span mapping|mapeamento de posicoes|mapa de posicoes",
     "correlate spans in the original file and virtual file",
     "Cada span mapping relaciona um intervalo do arquivo original a um intervalo do arquivo virtual. "
     "Isso permite localizar no original o trecho que o TypeScript analisou."},
    {mappers, "outputextensions|output extensions|extensoes de saida",
     "TypeScript emits declaration files with the correct file extensions",
     "O campo `outputExtensions` informa a extensão de saída esperada. No exemplo do Ember, `.gts` corresponde a `.js`. "
     "A declaração de `Component.gts` passa a ser `Component.d.ts` e as importações relativas usam `.js`."},
    {"ts-handbook-v2", "generics|generic|genericos|generico|tipos genericos|funcoes genericas|generic functions|genericas",
     "being able to create a component that can work over a variety of types",
     "Com genéricos, uma função pode trabalhar com vários tipos sem perder a relação entre a entrada e a saída. "
     "Em `function identidade<T>(valor: T): T { return valor }`, o TypeScript infere `T` a partir do argumento. "
     "Se você passar um número, o retorno também será um número."},
    {"ts-handbook-v2", "interfaces|interface",
     "An _interface declaration_ is another way to name an object type",
     "Uma interface dá nome ao formato de um objeto. Por exemplo, `interface Ponto { x: number; y: number }` "
     "exige que o objeto tenha as propriedades numéricas `x` e `y`."},
    {"ts-handbook-v2", "type aliases|type alias|alias de tipo|apelidos de tipos",
     "A _type alias_ is exactly that",
     "Um alias dá um nome a um tipo. Com `type Id = string | number`, você pode usar `Id` em qualquer lugar "
     "que aceite um texto ou um número."},
    {"ts-handbook-v2", "keyof|operador keyof", "operator takes an object type and produces",
     "O operador `keyof` produz uma união das chaves de um tipo de objeto. Para `{ x: number; y: number }`, "
     "o resultado é `\"x\" | \"y\"`."},
    {"ts-handbook-v2", "mapped types|mapped type|tipo mapeado|tipos mapeados",
     "A mapped type is a generic type",
     "Um tipo mapeado percorre as chaves de outro tipo para criar propriedades. Por exemplo, "
     "`{ [K in keyof T]: boolean }` mantém as chaves de `T` e troca os valores por booleanos."},
    {"ts-handbook-v2", "conditional types|conditional type|tipo condicional|tipos condicionais",
     "_Conditional types_ help describe the relation",
     "Um tipo condicional escolhe um de dois tipos. Em `T extends U ? X : Y`, se `T` pode ser atribuído a `U`, "
     "o resultado é `X`. Caso contrário, é `Y`."},
    {"ts-handbook-v2", "function overloads|overloads|sobrecarga de funcoes|sobrecargas",
     "can be called in different ways by writing _overload signatures_",
     "A sobrecarga descreve várias maneiras de chamar a mesma função. Declare uma assinatura para cada forma de chamada "
     "e depois uma única implementação compatível com todas elas."},
    {"ts-handbook-v2", "union type|union types|uniao de tipos|tipos de uniao|tipo de uniao",
     "A union type is a type formed from two or more other types",
     "Uma união aceita valores de qualquer um dos tipos indicados. Por exemplo, `string | number` aceita um texto ou um número."},
    {"ts-handbook-v2", "narrowing|estreitamento de tipos|refinamento de tipos",
     "the process of refining types to more specific types",
     "Narrowing é o refinamento de um tipo pelo fluxo do programa. Se `x` é `string | number`, dentro de "
     "`if (typeof x === \"string\")` o TypeScript sabe que `x` é uma string."},
    {"ts-tsconfig-reference", "strict|modo strict", "flag enables a wide range of type checking behavior",
     "A opção `strict` ativa em conjunto várias verificações de tipos mais rigorosas. É possível desativar verificações individuais."},
    {"ecma262", "promise all", "Promise.all ( iterable )",
     "`Promise.all` recebe um iterável e devolve uma promessa. Se todos os itens forem resolvidos com sucesso, "
     "o resultado é uma lista de valores na ordem de entrada. A primeira rejeição rejeita a promessa conjunta."},
    {"ecma262", "array prototype map|array map", "map calls callback once for each element in the array",
     "`map` chama a função uma vez por elemento existente, em ordem, e cria um novo array com os resultados. "
     "Ele pula as posições vazias de arrays esparsos."}
};

std::string words(const std::string &input) {
    auto s = fold(input);
    for (char &c : s)
        if (static_cast<unsigned char>(c) < 128 && !(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9')) c = ' ';
    return " " + fold(s) + " ";
}

bool has(const std::string &s, const std::string &term) {
    return s.find(" " + term + " ") != std::string::npos;
}

std::vector<std::string> terms(const std::string &s) {
    static const std::string skip =
        " o a as os um uma uns umas e ou de do da dos das no na nas nos ao aos em com para pra por que qual quais "
        " como quem onde quando isso esse essa este esta ele ela eles elas se sao serve servem funciona funcionam utilidade finalidade proposito funcao importancia vantagem vantagens "
        " me fala fale explique explica explicar mostre quero saber sobre poderia pode voce favor significa fazem faz "
        " manual documento segundo diz texto exemplo exemplos localizar trecho pagina livro usar uso utiliza utilizar encontre encontrar dar detalhe detalhes ";
    std::istringstream in(s);
    std::vector<std::string> result;
    for (std::string word; in >> word;)
        if (!has(skip, word) && std::find(result.begin(), result.end(), word) == result.end()) result.push_back(word);
    return result;
}

// A word may be the alphabetic part of an identifier (binary64, draft1).
// Keep exact matching for numbered queries so HTTP/2 cannot match HTTP/3.
bool contains_key(const std::string &line, const std::string &key) {
    if (has(line, key)) return true;
    if (key.size() < 4 || key.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos) return false;
    const auto letter = [](char c) { return c >= 'a' && c <= 'z'; };
    for (size_t i = line.find(key); i != std::string::npos; i = line.find(key, i + 1)) {
        if (i > 0 && i + key.size() < line.size() && !letter(line[i-1]) && !letter(line[i+key.size()])) return true;
    }
    return false;
}

bool matches(const std::string &q, const Note &note) {
    std::istringstream topics(note.topics);
    for (std::string topic; std::getline(topics, topic, '|');)
        if (has(q, topic)) return true;
    return false;
}

std::string id(const Book &book) {
    return book.imported ? "" : std::filesystem::u8path(book.path).stem().u8string();
}

bool location_request(const std::string &q) {
    return has(q, "onde") || has(q, "localizar") || has(q, "trecho") || has(q, "pagina");
}

// Validate the whole request. A topic in an unrelated question is not
// sufficient, and short follow-ups need an active document for context.
const Note *note_for(const std::string &q, const std::vector<std::string> &keys,
                     const std::string &active) {
    const bool mapper = matches(q, notes[0]);
    const bool config = has(q, "tsconfig json");
    const Note *chosen = nullptr;
    for (const auto &note : notes) {
        if (note.volume == mappers && active != mappers && !mapper && !has(q, "outputextensions")) continue;
        if (!matches(q, note)) continue;
        const auto topics = words(note.topics);
        const auto context = mapper ? words(notes[0].topics) : std::string();
        const bool valid = std::all_of(keys.begin(), keys.end(), [&](const std::string &key) {
            if (has(topics, key) || has(context, key)) return true;
            if (key == "typescript" || key == "ts") return std::string(note.volume).rfind("ts-",0) == 0;
            if (key == "javascript" || key == "js" || key == "ecmascript") return std::string(note.volume) == "ecma262";
            if (std::string(note.volume) == "ts-tsconfig-reference" && config && (key == "tsconfig" || key == "json")) return true;
            return has(" diga dizer faco fazermos usa usam retorna retornam devolve mostra gostaria preciso opcao ", key);
        });
        if (valid) chosen = &note;
    }
    return chosen;
}

}  // namespace

// A compact filter per built-in volume rules out missing trigrams. A
// collision only causes an extra read: the original passage is always checked.
namespace {
size_t trigram(const std::string &s, size_t i) {
    return ((static_cast<unsigned char>(s[i])*257u + static_cast<unsigned char>(s[i+1]))*251u
            + static_cast<unsigned char>(s[i+2])) & 65535u;
}
}

bool Library::open_candidate(Library &reader, size_t i, const std::vector<std::string> &keys) {
    const auto &path = reader.books[i].path;
    std::error_code ec;
    const auto modified = std::filesystem::last_write_time(std::filesystem::u8path(path), ec);
    if (ec) return false;
    const auto stamp = modified.time_since_epoch().count();
    auto cached = filters_.find(path);
    if (cached != filters_.end() && cached->second.stamp == stamp) {
        for (const auto &key : keys) {
            for (size_t j = 0; j+2 < key.size(); ++j)
                if (!cached->second.bits[trigram(key,j)]) return false;
        }
        return reader.open(i);
    }
    if (!reader.open(i)) return false;
    auto &filter = filters_[path];
    filter.bits.reset();
    for (size_t j = 0; j+2 < reader.folded_.size(); ++j)
        filter.bits.set(trigram(reader.folded_,j));
    filter.stamp = stamp;
    return true;
}

std::vector<Answer> Library::search(const std::string &question, bool literal) {
    return search_impl(question, literal, false);
}

std::vector<Answer> Library::search_impl(const std::string &question, bool literal, bool first_only) {
    if (literal || !current() || current()->imported || current()->group != "TypeScript")
        return search_one(question, literal, first_only);
    const auto q = words(question);
    auto keys = terms(q);
    if (keys.empty() || keys.size() > 32) return {};
    const auto *topic = location_request(q) ? nullptr : note_for(q, keys, id(*current()));
    const bool dedicated = topic && id(*current()) != topic->volume;
    if (!dedicated) {
        auto local = search_one(question, false, first_only);
        if (!local.empty()) return local;
    }

    // The TypeScript website ships as separate volumes. Prefer a dedicated
    // topic over incidental mentions elsewhere. Never search private imports.
    Library related("", "");
    for (const auto &book : books) {
        if (!book.imported && book.group == current()->group && book.path != current()->path)
            related.books.push_back(book);
    }
    if (related.books.empty()) return dedicated ? search_one(question, false, first_only) : std::vector<Answer>{};
    auto hits = related.search_one(question, false, first_only);
    if (hits.empty() && dedicated) {
        auto local = search_one(question, false, first_only);
        if (!local.empty()) return local;
    }
    if (hits.empty()) {
        // Only route to prose with all requested terms. Generic follow-ups
        // such as "como configurar?" need the context of the active volume.
        if (keys.size() == 1 && (keys.front().size() < 4 ||
            has(" configurar configuracao configuro instalar protocolo processo comunicacao ", keys.front()))) return {};
        std::stable_sort(related.books.begin(), related.books.end(), [&](const Book &a, const Book &b) {
            const auto relevance = [&](const Book &book) {
                return std::count_if(keys.begin(), keys.end(), [&](const auto &key) {
                    return book.keywords.find(key) != std::string::npos;
                });
            };
            return relevance(a) > relevance(b);
        });
        if (keys.size() > 1 && (has(q, "no typescript") || has(q, "em typescript")))
            keys.erase(std::remove(keys.begin(), keys.end(), "typescript"), keys.end());
        for (size_t i = 0; i < related.books.size(); ++i) {
            if (!open_candidate(related, i, keys)) continue;
            hits = related.search_one(question, false, first_only);
            if (!hits.empty()) break;
        }
    }
    if (hits.empty() || !related.current()) return {};
    // Commit a switch only after verifying the passage. Keep the original
    // catalogue (including personal entries) and its indices stable.
    for (size_t i = 0; i < books.size(); ++i) {
        if (books[i].path != related.current()->path) continue;
        index_ = i;
        body_.swap(related.body_);
        folded_.swap(related.folded_);
        offsets_.swap(related.offsets_);
        folded_offsets_.swap(related.folded_offsets_);
        error.clear();
        return hits;
    }
    return {};
}

std::vector<Answer> Library::search_one(const std::string &question, bool literal, bool first_only) {
    const auto q = words(question);
    auto keys = terms(q);
    if (!literal && (keys.empty() || keys.size() > 32)) return {};
    const auto selected = current() ? id(*current()) : "";
    const Note *chosen = literal ? nullptr : note_for(q, keys, selected);
    if (current() && chosen && selected != chosen->volume) chosen = nullptr;
    const bool automatic = !current();
    if (automatic && chosen) {
        if (books.empty()) scan();
        for (size_t i = 0; i < books.size(); ++i)
            if (id(books[i]) == chosen->volume) { open(i); break; }
    }
    if (!current()) return {};
    const bool locate = literal || location_request(q);
    std::vector<Answer> results;
    // Resolve a folded byte position to the original line, preserving accents,
    // whitespace, and original page breaks for both the reader and citations.
    auto locate_phrase = [&](const std::string &term, const char *summary) {
        const std::string needle = fold(term);
        if (needle.empty()) return;
        for (size_t p : find(term)) {
            const auto pos = folded_.find(needle, folded_offsets_[p]);
            if (pos == std::string::npos) continue;
            const auto last = std::upper_bound(folded_offsets_.begin(), folded_offsets_.end(), pos + needle.size()-1);
            const size_t end_page = static_cast<size_t>(last - folded_offsets_.begin()-1);
            const size_t target = pos-folded_offsets_[p];
            size_t start = offsets_[p];
            while (start < offsets_[p+1]) {
                const auto nl = body_.find('\n', start);
                if (nl >= offsets_[p+1] || fold(body_.substr(offsets_[p], nl-offsets_[p])).size() > target) break;
                start = nl+1;
            }
            if (start == offsets_[p+1]) start = offsets_[p];
            results.push_back({summary ? summary : "", p, summary != nullptr, start-offsets_[p], end_page});
            if (summary) break;
        }
    };
    if (literal) {
        locate_phrase(question, nullptr);
        return results;
    }
    if (chosen && !locate) locate_phrase(chosen->anchor, chosen->summary);
    if (automatic && chosen && !locate && results.empty()) { close(); return {}; }
    if (first_only && !results.empty()) return results;
    // Handbook notes list the original English term first. Use it for
    // related passages even when the reader asked in Portuguese.
    if (chosen && !locate && id(*current()) == "ts-handbook-v2") {
        const std::string topics(chosen->topics);
        keys = terms(words(topics.substr(0,topics.find('|'))));
    }

    // Rank passages throughout the book. Never use the reader's visible page
    // as a filter or a tie breaker. Each result represents one source page.
    if (current()->group == "TypeScript" && keys.size() > 1 && (has(q, "no typescript") || has(q, "em typescript")))
        keys.erase(std::remove(keys.begin(), keys.end(), "typescript"), keys.end());
    if (keys.empty()) return results;
    const auto &longest = *std::max_element(keys.begin(), keys.end(),
        [](const auto &a, const auto &b) { return a.size() < b.size(); });
    std::string phrase;
    for (const auto &key : keys) phrase += (phrase.empty() ? "" : " ") + key;
    std::vector<std::pair<int,Answer>> ranked;
    const auto all_keys = [&](const std::string &normalized) {
        return std::all_of(keys.begin(), keys.end(), [&](const auto &key) { return contains_key(normalized, key); });
    };
    // Skip expensive passage scoring when a word is absent from the book.
    for (const auto &key : keys) {
        if (folded_.find(key) == std::string::npos) {
            if (automatic && results.empty()) close();
            return results;
        }
    }
    constexpr size_t span = 560;
    for (size_t p : find(longest)) {
        if (!results.empty() && p == results.front().page) continue;
        const auto base = offsets_[p], limit = offsets_[p+1];
        const auto f = folded_offsets_[p];
        const auto window = folded_.substr(f > span ? f-span : 0,
            (p+1 < pages() ? folded_offsets_[p+1] : folded_.size()) - f + span*2);
        if (!std::all_of(keys.begin(), keys.end(), [&](const auto &key) {
                return window.find(key) != std::string::npos;
            })) continue;
        Answer best;
        int score = 0;
        auto consider = [&](size_t begin, size_t end, bool single) {
            while (begin < end && static_cast<unsigned char>(body_[begin]) <= 32) ++begin;
            while (end > begin && static_cast<unsigned char>(body_[end-1]) <= 32) --end;
            if (end <= begin || end-begin > 660) return;
            auto excerpt = body_.substr(begin, end-begin);
            const auto normalized = words(excerpt);
            if (!all_keys(normalized)) return;
            if (!single) {
                // Keep consecutive lines containing the requested terms and
                // avoid attributing a match to unrelated preceding material.
                while (true) {
                    const auto nl = body_.find('\n', begin);
                    if (nl >= end || !all_keys(words(body_.substr(nl+1,end-nl-1)))) break;
                    begin = nl+1;
                }
                while (end > begin) {
                    const auto nl = body_.rfind('\n', end-1);
                    if (nl == std::string::npos || nl < begin || !all_keys(words(body_.substr(begin,nl-begin)))) break;
                    end = nl;
                }
                if (begin < base && end > base && all_keys(words(body_.substr(base,end-base)))) begin = base;
                if (begin >= limit || end <= base) return;
                excerpt = body_.substr(begin,end-begin);
            }
            int rank = single ? 100 : 25;
            if (has(normalized, phrase)) rank += 24;
            if (has(normalized, "is") || has(normalized, "are") || has(normalized, "e") ||
                has(normalized, "permite") || has(normalized, "define")) rank += 15;
            if (excerpt.size() >= 35 && excerpt.size() <= 350) rank += 12;
            if (excerpt[0] == '#' || excerpt[0] == '[' || excerpt.find("](") != std::string::npos) rank -= 9;
            if (excerpt.find("....") != std::string::npos || excerpt.find("http://") != std::string::npos) rank -= 20;
            if (rank <= score) return;
            const size_t first = static_cast<size_t>(std::upper_bound(offsets_.begin(), offsets_.end(), begin)-offsets_.begin()-1);
            const size_t last = static_cast<size_t>(std::upper_bound(offsets_.begin(), offsets_.end(), end-1)-offsets_.begin()-1);
            score = rank;
            best = {std::move(excerpt), first, false, begin-offsets_[first], last};
        };
        for (size_t start = base; start < limit;) {
            const auto end = std::min(body_.find('\n', start), limit);
            if (end-start <= 640 && fold(body_.substr(start, end-start)).find(longest) != std::string::npos)
                consider(start, end, true);
            start = end+1;
        }
        // A definition can cross a line or a page, or occur inside a long
        // paragraph. Build overlapping UTF-8 windows around each candidate.
        if (!score) {
            const size_t left = base > span ? base-span : 0;
            const size_t right = std::min(body_.size(), limit+span);
            for (size_t start = left; start < right; start += span/3) {
                size_t a = start, b = std::min(right, start+span);
                while (a < b && (static_cast<unsigned char>(body_[a]) & 192) == 128) ++a;
                if (b < body_.size()) while (b > a && (static_cast<unsigned char>(body_[b]) & 192) == 128) --b;
                if (a < limit && b > base) consider(a, b, false);
            }
        }
        if (score) ranked.emplace_back(score, std::move(best));
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    std::vector<bool> seen(pages());
    if (!results.empty()) seen[results.front().page] = true;
    for (auto &entry : ranked) {
        if (seen[entry.second.page]) continue;
        seen[entry.second.page] = true;
        results.push_back(std::move(entry.second));
    }
    if (automatic && results.empty()) close();
    return results;
}

Answer Library::answer(const std::string &question) {
    auto results = search_impl(question, false, true);
    return results.empty() ? Answer{} : std::move(results.front());
}
}  // namespace manuals
