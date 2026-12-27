# Opções da CLI

Veja os parâmetros de entrada, geração, memória e diagnóstico do smolmoe, com valores padrão e a ajuda extraída do código.

## Parâmetros mais usados

| Opção | Padrão | Descrição |
|---|---|---|
| `--model ARQUIVO` | modelo embutido | Caminho do arquivo `.smoe` |
| `--config ARQUIVO` | embutida no `.smoe` | Caminho da `config.ini` (necessário só em `.smoe` v1/v2 sem config embutida) |
| `--tokenizer ARQUIVO` | embutido no `.smoe` | Caminho do `.qbp` ou `.spb` |
| `-i`, `--interactive` | ligado sem `--prompt` | Inicia o chat multi-turno no terminal |
| `--chat` | desligado | Aplica o template de chat de 1 turno ao usar `--prompt` |
| `--prompt TEXTO` | — | Gera uma única resposta e encerra |
| `--system TEXTO` | PT-BR curto | Define o prompt de sistema do chat |
| `--no-tools` | ferramentas ligadas | Desativa `data_atual`, `dias_ate`, `calcular`, `converter` e `contar` no chat |
| `--tools LISTA` | todas | Oferece só as ferramentas da lista, separadas por vírgula (ex.: `--tools data_atual`) |
| `--prefix-cache ARQUIVO` | desligado | Guarda o prompt de sistema processado; os chats seguintes pulam o prefill dele |
| `--now AAAA-MM-DDTHH:MM` | relógio local | Fixa data/hora para as ferramentas |
| `--shell NOME\|CAMINHO` | shell pai | Define o shell das receitas e de `!comando` (`pwsh`, `bash`, `cmd`...) |
| `--shell-escape` / `--no-shell-escape` | desligado | Liga a execução de `!comando` e `/rodar` / deixa desligada; vale a última |
| `--no-command-check` / `--command-check` | ligado no terminal | Desliga a conferência dos comandos das respostas / liga também com entrada por pipe |
| `--check-commands ARQUIVO` | — | Confere os comandos de um texto nesta máquina (PowerShell ou sh), sem modelo |
| `--manual` | desligado | Modo Manual, sem modelo: comandos fixos de leitura com fonte, nunca executados; com `--prompt`, uma pergunta só |
| `--tokens N` | `64` (`512` no chat) | Máximo de novos tokens gerados |
| `--context N` | `min(modelo, 2048)` | Tamanho do cache KV em tokens |
| `--threads N` | núcleos físicos | Número de threads de trabalho |
| `--temperature X` | `0` (guloso) | Temperatura de amostragem (`> 0` ativa top-k/top-p) |
| `--top-k N` / `--top-p X` | `40` / `0.95` | Limites da amostragem estocástica |

Execute `smolmoe --help` ou `smolmoe-gui --help` para ver todas as flags de diagnóstico (`--profile`, `--perplexity`, `--trace`, `--hash-logits`).



## Ajuda completa da versão em desenvolvimento

Extraída de [src/main.c](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/src/main.c). Para confirmar as opções do seu binário, use `--help`. As opções `--buscar-manual` e `--modo-manuais` chegaram depois da v0.6.0.

```text
usage: smolmoe [--model] <FILE|DIR|qwen|qwen-q5|qwen-1.5b|gemma|phi|dolphin|deepseek|granite|stories> [--prompt TEXT] [options]
       qwen-pt.exe [--prompt TEXT] [options]     (self-contained bundle: no files needed)
  Without a prompt, a chat model starts an interactive conversation.
  --config/--tokenizer default to config.ini and tokenizer.qbp/.spb beside the model,
  or to the copies embedded by smolmoe-bundle.

input
  --prompt-file FILE   raw UTF-8/byte prompt instead of --prompt
  --chat               wrap the prompt in the model's single-turn chat template
  --interactive, -i    multi-turn chat on stdin/stdout (default without a prompt)
  --system TEXT        chat system message (default: Brazilian Portuguese)
  --prefix-cache FILE  keep the processed system prompt in FILE: later chats skip its prefill
                       (checked against this model and prompt at every start; rebuilt when stale)
  --no-tools           chat without the built-in tools (date, days until a date, calc, convert, count)
  --tools LIST         only these tools, comma-separated: data_atual,dias_ate,calcular,converter,contar
  --now YYYY-MM-DDTHH:MM  fixed local time for the tools (default: the clock)
  --shell NAME|PATH    the chat's shell (recipes, and "!command" with --shell-escape): pwsh, cmd, bash, sh...
                       (default: the shell that started smolmoe, else the system's)
  --shell-escape       let a typed "!command" and /rodar run in the shell (off by default)
  --no-shell-escape    never run them (the default; the last of the two flags wins)
  --no-command-check   do not look up the reply's commands on this machine (PowerShell or sh)
  --command-check      also look them up when input is piped (off there by default)
  --no-book            no command book examples before maintenance questions (PowerShell or bash)
  --book               also put them before a --chat prompt (off there by default)
  --manuais FILE       command manuals (make manuais) or Brazilian Portuguese guide (make manuais-pt-br)
                       (default: SMOLMOE_MANUAIS, else none)
  --modo-manuais MODE  preciso (default): by name, then by task, with the closest examples; rapido: only the
                       first command named, with one example (independent of --fast)
generation
  --tokens N           max new tokens (default 64; 512 per reply in chat)
  --temperature X      0 = greedy (default), positive = sample
  --top-k N            sample among the N most likely tokens (default 40, 0 = all)
  --top-p X            nucleus sampling mass in (0,1] (default 0.95)
  --seed N             nonzero sampling seed (default 1)
resources
  --context N          KV cache positions (default min(config, 2048))
  --threads N          worker threads (default: physical cores)
  --batch N            prompt tokens per forward pass (default 32)
  --memory-mib N       heap ceiling, excluding mapped weights (default 512 plus the KV cache of up to 2048 positions)
  --kv-f16             store the KV cache in float16 (half the memory; opt-in, numerics change)
  --scalar             disable SIMD kernels
  --fast               lane-wise FMA dots; not bit-identical to the default
diagnostics
  --stats FILE         JSON statistics (always printed to stderr)
  --trace FILE         exact hexadecimal logits of every processed token
  --hash-logits        FNV-1a64 of every raw logit, reported in the stats
  --profile            forward-pass time split by phase, reported in the stats
  --token-ids FILE     prompt and generated token IDs, one per line
  --perplexity         score the prompt (teacher-forced NLL, perplexity); no generation
  --tokenize-only      encode and render the prompt; no weights needed
  --manual             Manual mode, no weights: one fixed read-only command (kernel, system version,
                       free disk space, size of each folder, processes by CPU or memory) per question,
                       with its source; never runs it. With --prompt: one question; otherwise interactive
  --buscar-manual      no weights: print the examples --manuais has for the --prompt question, with their
                       source, and exit; runs nothing. Takes only --prompt, --manuais,
                       --modo-manuais and --shell.
                       Exit code 2: no page for the question; 1: bad usage or manuals file
  --check-commands FILE  look up the commands in FILE (a reply) on this machine (--shell: which),
                       as the chat does after each reply; no weights needed
  --version, --help

SMOLMOE_KV_CACHE=DIR makes the chat keep each system prompt's KV in DIR and reload it on
the next launches; the first one with a model hashes the whole file to identify it. By
default the chat only reuses what is already valid in the user cache directory and writes
nothing there; SMOLMOE_KV_CACHE=0 ignores that too. --prefix-cache FILE keeps one prompt
in a file you name, without the hash.
```

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/cli/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/README.md)
