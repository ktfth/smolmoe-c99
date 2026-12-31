#include "args.h"

#include <cstring>

extern "C" {
#include "config.h"
#include "platform.h"
#include "util.h"
}

namespace {

constexpr uint32_t kMaxThreads = 256;

}  // namespace

const char *gui_usage() {
    return "smolmoe-gui " SMOLMOE_VERSION " - chat local numa janela\n\n"
           "uso: smolmoe-gui [MODELO.smoe] [opções]\n"
           "  Sem modelo, abre o que vem dentro do executável (smolmoe-bundle) ou pede um arquivo.\n"
           "  O .smoe pode ser autocontido ou ter config.ini e tokenizer.qbp ao lado.\n\n"
           "  Use kimi-k3 ou kimi-k3-q5 para consultar manuais e testar a continuação de texto.\n"
           "  --context N   posições do KV cache (padrão 4096, limitado ao do modelo)\n"
           "  --threads N   threads de cálculo (padrão: os núcleos físicos)\n"
           "  --manuais ARQ catálogo de comandos, português ou RFCs (padrão: SMOLMOE_MANUAIS)\n"
           "  --modo-manuais MODO  preciso (padrão) ou rapido: só o primeiro comando citado, com um exemplo\n"
           "  --manual      consulta sem modelo. Use --manuais manuais/pt-br.smman ou manuais/rfc.smman\n"
           "  --version, --help\n";
}

const char *gui_version() { return "smolmoe-gui " SMOLMOE_VERSION "\n"; }

GuiArgs parse_gui_args(int argc, char **argv) {
    GuiArgs args;
    for (int a = 1; a < argc; ++a) {
        const char *opt = argv[a];
        if (!std::strcmp(opt, "--help") || !std::strcmp(opt, "-h")) {
            args.help = true;
        } else if (!std::strcmp(opt, "--manual")) {
            args.manual = true;
        } else if (!std::strcmp(opt, "--version")) {
            args.version = true;
        } else if (!std::strcmp(opt, "--context") || !std::strcmp(opt, "--threads")) {
            if (a + 1 >= argc) die("missing argument for %s", opt);
            const bool context = !std::strcmp(opt, "--context");
            const uint32_t value = parse_u32(argv[++a], context ? MAX_CONTEXT : kMaxThreads, opt + 2);
            if (!value) die("%s must be positive", opt);
            (context ? args.session.context : args.session.threads) = value;
        } else if (!std::strcmp(opt, "--manuais")) {
            if (a + 1 >= argc) die("missing argument for %s", opt);
            args.session.manuais = argv[++a];
        } else if (!std::strcmp(opt, "--modo-manuais")) {
            if (a + 1 >= argc) die("missing argument for %s", opt);
            const char *mode = argv[++a];
            args.session.manuais_fast = !std::strcmp(mode, "rapido");
            if (!args.session.manuais_fast && std::strcmp(mode, "preciso"))
                die("--modo-manuais must be preciso or rapido, not %s", mode);
        } else if (opt[0] == '-' && opt[1]) {
            die("unknown option: %s (see --help)", opt);
        } else if (!args.model.empty()) {
            die("only one model file: %s", opt);
        } else {
            args.model = opt;
        }
    }
    if (args.manual && !args.model.empty()) die("--manual needs no model file");
    if (args.session.manuais.empty()) {
        char path[1024];
        const int got = env_utf8("SMOLMOE_MANUAIS", path, sizeof(path));
        if (got == 2) die("SMOLMOE_MANUAIS is longer than %u bytes", static_cast<unsigned>(sizeof(path) - 1));
        if (got == 1 && path[0]) args.session.manuais = path;
    }
    return args;
}
