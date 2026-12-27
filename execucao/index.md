# Modos de execução

Escolha entre chat, geração para scripts, navegador e empacotamento de um executável próprio para o seu sistema.

São três interfaces (terminal, janela e navegador) e duas origens (arquivos prontos do Release ou compilados da
fonte). Esta página diz qual escolher e como começar em cada sistema. Os detalhes de cada uma ficam nos guias
indicados.

## Qual escolher

| Você quer... | Caminho | Sistemas |
|---|---|---|
| Clicar e conversar | [Janela com o modelo dentro](https://smolmoe-c99.aldeia-viva.com.br/execucao/#1-janela) | Windows (no Release desde a v0.4.0); Linux e macOS compilando |
| Conversar no terminal, sem instalar nada | [Chat no terminal, arquivo único](https://smolmoe-c99.aldeia-viva.com.br/execucao/#2-chat-no-terminal-arquivo-único) | Windows, Linux, macOS, Termux |
| Usar outro modelo (Gemma 3 1B, Phi-4-mini, Q5) | [Programa e modelo separados](https://smolmoe-c99.aldeia-viva.com.br/execucao/#3-programa-e-modelo-separados) | Todos |
| Uma resposta para um script | [Uma resposta e sai](https://smolmoe-c99.aldeia-viva.com.br/execucao/#4-uma-resposta-e-sai-scripts) | Todos |
| Conversar no navegador, sem binário nativo | [Navegador, no seu computador](https://smolmoe-c99.aldeia-viva.com.br/execucao/#5-navegador-no-seu-computador) | Chrome ou Edge recentes (testado no Chrome) |
| Um executável seu, com outro modelo dentro | [Montar seu próprio arquivo único](https://smolmoe-c99.aldeia-viva.com.br/execucao/#6-montar-seu-próprio-arquivo-único) | Todos |
| Mexer no código | [Compilar da fonte](https://smolmoe-c99.aldeia-viva.com.br/execucao/#7-compilar-da-fonte) | Windows (MSYS2), Linux, macOS |

Nos modelos com template de chat, as interfaces usam o mesmo motor de conversa e as cinco ferramentas locais —
`data_atual`, `dias_ate`, `calcular`, `converter` e `contar`. O navegador dá as mesmas respostas do nativo. Nenhum
deles manda texto para fora do computador.

### Qual modelo

| Modelo | Arquivo | Memória | Bom para |
|---|---|---|---|
| **Qwen2.5-0.5B Q8** (padrão) | `qwen2.5-0.5b-instruct-q8.smoe`, 560 MB | ~0,6 GB | Chat em português, com as ferramentas. É o que vem dentro do `qwen-pt`. |
| Qwen2.5-0.5B Q5 | `qwen2.5-0.5b-instruct-q5.smoe`, 340 MB | ~0,4 GB | O mesmo modelo, para quando falta memória. Não é mais rápido. |
| Gemma 3 1B Instruct | `models/gemma-3-1b-it/` (converter localmente) | ~1,2 GB | Chat em português com as cinco ferramentas; requer acesso autorizado ao checkpoint no Hugging Face. |
| Gemma 3 270M Instruct | `models/gemma-3-270m-it/` (converter localmente) | não medido | A arquitetura e o conversor estão implementados, mas o uso com esses pesos ainda não foi validado ponta a ponta. |
| Phi-4-mini (3,8B) | `phi-4-mini-instruct.smoe.001` a `.003` (juntar) | 4,4 GB | Português e contas melhores, a ~4 tokens/s. Oferece as cinco ferramentas. Não cabe no navegador. |
| TinyStories 15M | `tinystories-15m.smoe`, 28 MB | pouca | Testar se roda. Escreve historinhas em inglês e não conversa (a janela e o navegador o recusam). |

de download de cada sistema estão em [INSTALL.md](https://smolmoe-c99.aldeia-viva.com.br/instalacao/).

## 1. Janela

O chat numa janela, com a resposta chegando aos poucos, botão de parar e as ferramentas. Guia completo em
[DESKTOP.md](https://smolmoe-c99.aldeia-viva.com.br/desktop/).

- **Windows:** baixe `qwen-pt-gui-windows-x64.exe` e dê dois cliques. Para abrir outro modelo, use o
  `smolmoe-gui-windows-x64.exe` e escolha o `.smoe` na janela, ou arraste o arquivo para cima dela.
- **Linux:** `sudo apt install g++ make pkg-config libglfw3-dev`, `make gui` e depois `build/smolmoe-gui modelo.smoe`.
- **macOS:** `brew install glfw`, `make gui` e depois `build/smolmoe-gui modelo.smoe`.
- **Termux:** não tem; use o chat no terminal.

A janela está no Release desde a v0.4.0.

## 2. Chat no terminal, arquivo único

O programa e o Qwen num executável só, como o llamafile: baixe, rode e converse.

| Sistema | Arquivo | Rodar |
|---|---|---|
| Windows | `qwen-pt-windows-x64.exe` | dois cliques, ou `.\qwen-pt-windows-x64.exe` no PowerShell |
| Linux x64 | `qwen-pt-linux-x64` | `chmod +x qwen-pt-linux-x64 && ./qwen-pt-linux-x64` |
| Linux ARM64 e Termux | `qwen-pt-linux-arm64` | o mesmo; no Termux, na pasta `~` (em `/sdcard` o Android não deixa executar) |
| macOS (Intel e Apple Silicon) | `qwen-pt-macos` | `chmod +x qwen-pt-macos && ./qwen-pt-macos` |

Os binários de Linux são estáticos e rodam em qualquer distribuição.

No chat:
- `/limpar` começa outra conversa, e `/sair` encerra;
- uma linha que começa com `!` roda no shell, como em `!dir` ou `!git status` (veja o README).

## 3. Programa e modelo separados

Para trocar de modelo sem baixar outro executável: o programa `smolmoe-<sistema>` com `--model`.

```sh
./smolmoe-linux-x64 --model qwen2.5-0.5b-instruct-q5.smoe          # chat com o Q5
./smolmoe-linux-x64 --model phi-4-mini-instruct.smoe               # Phi-4-mini, depois de juntar as partes
make chat gemma                                                     # Gemma 3 1B no terminal; na primeira vez baixa e converte os pesos
make run-gui gemma                                                  # Gemma 3 1B na janela
```

No Windows, o comando é `.\smolmoe-windows-x64.exe --model ...`. Juntar as partes do Phi-4-mini está em
[INSTALL.md](https://smolmoe-c99.aldeia-viva.com.br/instalacao/#phi-4-mini-modelo-maior). A conversão automática do Gemma exige `HF_TOKEN` e aceite dos termos
no Hugging Face; veja [MODELS.md](https://smolmoe-c99.aldeia-viva.com.br/modelos/).

Os `.smoe` do Release são autocontidos. Um `model.smoe` sem configuração dentro, como os de `models/<nome>/`
baixados por `bun scripts/fetch-models.ts`, precisa também de `--config config.ini --tokenizer tokenizer.qbp`. Na
janela basta que esses arquivos estejam na mesma pasta.

## 4. Uma resposta e sai (scripts)

```sh
./qwen-pt-linux-x64 --chat --prompt "Quanto é 7 mais 5? Responda apenas com o número."   # escreve 12 e sai
echo "Resuma: ..." | ./qwen-pt-linux-x64                                                # chat lendo do pipe
```

- **A saída:** o texto vai para o stdout, e uma linha JSON com as estatísticas vai para o stderr.
- **Sem `--shell-escape`** (o padrão, no pipe e no terminal), o `!comando` e o `/rodar` não executam: um arquivo não roda nada.
- **Para repetir execuções:** `--now AAAA-MM-DDTHH:MM` fixa a hora das ferramentas, e `--temperature 0` (o padrão)
  dá sempre a mesma resposta.

As opções estão no README e em `--help`.

## 5. Navegador, no seu computador

A página `web/` roda o modelo inteiro no navegador, em WebAssembly. Ela fica para uso local por enquanto, sem
publicação na internet. Guia em [WEB.md](https://smolmoe-c99.aldeia-viva.com.br/webassembly/).

```sh
make run-web                         # compila a página e abre http://localhost:8080/
make ZIG=/caminho/do/zig web     # precisa do zig 0.13 e do bun
bun scripts/serve-web.ts         # http://localhost:8080/
```

Abra o endereço no Chrome ou no Edge e use "Abrir arquivo .smoe" com o `qwen2.5-0.5b-instruct-q8.smoe`.
- **Por que o servidor próprio:** abrir o `index.html` direto do disco não funciona. A página precisa dos cabeçalhos
  COOP/COEP que o `serve-web.ts` envia; sem eles, não há threads.
- **Velocidade:** ~11 tokens/s no Chrome, contra ~27 no nativo.
- **Abertura:** a primeira mensagem demora uns 20 s a mais, porque as instruções do modelo são processadas a cada
  abertura.

## 6. Montar seu próprio arquivo único

O `smolmoe-bundle` (no `smolmoe-tools-<sistema>.tar.gz`) junta um programa e um modelo num executável:

```sh
smolmoe-bundle --model modelo.smoe --exe smolmoe-linux-x64 --out meu-chat                 # chat no terminal
smolmoe-bundle --model modelo.smoe --exe smolmoe-gui-windows-x64.exe --out meu-chat.exe   # janela (Windows)
```

Um `.smoe` sem configuração dentro também leva `--config` e `--tokenizer`. O formato está em [FORMAT.md](https://smolmoe-c99.aldeia-viva.com.br/formato/).
Compilando da fonte, os atalhos de modelo fazem isso num comando só ([abaixo](https://smolmoe-c99.aldeia-viva.com.br/execucao/#um-atalho-por-modelo)).

## 7. Compilar da fonte

| Sistema | Ferramentas |
|---|---|
| Windows | MSYS2 UCRT64 com `mingw-w64-ucrt-x86_64-gcc` e um `make` (o do MSYS2, o `mingw32-make` ou o do winget). Roda no PowerShell, no cmd, no Git Bash ou no shell do MSYS2. |
| Linux | `gcc` ou `clang`, `make`; para a janela, também `g++`, `pkg-config` e `libglfw3-dev` |
| macOS | Xcode Command Line Tools; para a janela, `brew install glfw` |

Em todos: o [Bun](https://bun.sh) para baixar os modelos e rodar os testes, e o zig 0.13 só para o WebAssembly.

**No PowerShell e no cmd** o `make` funciona como no Git Bash. Basta o MSYS2 UCRT64 com o gcc, a pasta
`<msys2>\ucrt64\bin` no PATH e um `make`: o do MSYS2, o `mingw32-make` que vem com o gcc ou o do winget.
- **O shell:** o Makefile usa sozinho o shell que vem com o compilador.
- **O PATH:** durante o build, o Makefile põe a pasta do compilador na frente do PATH. Sem isso, outra pasta que viesse
  antes dela e tivesse uma DLL de mesmo nome fazia o gcc falhar sem mensagem nenhuma.

```sh
bun scripts/fetch-models.ts      # pesos em models/, com SHA-256 conferido
make                             # build/smolmoe, smolmoe-bundle, smolmoe-quantize
make gui                         # build/smolmoe-gui
make qwen                        # dist/qwen-pt: chat no terminal com o Qwen dentro (veja os atalhos abaixo)
make help                        # tudo o que dá para compilar
make ZIG=zig wasi web            # WebAssembly: módulos WASI para os testes e a página
make test                        # testes em C e de integração (bun test)
```

Para rodar o que foi compilado:

```sh
build/smolmoe --model models/qwen2.5-0.5b-instruct/model.smoe \
  --config models/qwen2.5-0.5b-instruct/config.ini --tokenizer models/qwen2.5-0.5b-instruct/tokenizer.qbp
build/smolmoe-gui models/qwen2.5-0.5b-instruct/model.smoe
```

### Um atalho por modelo

| Atalho | Gera em `dist/` | O que é |
|---|---|---|
| `make qwen` | `qwen-pt` | Chat no terminal com o Qwen2.5-0.5B Q8 (560 MB). `make qwen-pt` é o mesmo. |
| `make qwen-gui` | `qwen-pt-gui` | A janela com o Qwen Q8 |
| `make qwen-q5` | `qwen-pt-q5` | Terminal com o Qwen Q5: 340 MB, menos memória. O arquivo Q5 é gerado do Q8. |
| `make qwen-q5-gui` | `qwen-pt-q5-gui` | A janela com o Qwen Q5 |
| `make qwen-1.5b` | `qwen-1.5b` | Terminal com o Qwen2.5-1.5B Q8 (1,7 GB); baixa e converte na primeira vez (3,1 GB de download, ou `make qwen-1.5b-weights`) |
| `make qwen-1.5b-gui` | `qwen-1.5b-gui` | A janela com o Qwen2.5-1.5B |
| `make gemma` | `gemma-3-1b` | Terminal com o Gemma 3 1B; baixa e converte na primeira vez (requer `HF_TOKEN` e aceite dos termos) |
| `make gemma-gui` | `gemma-3-1b-gui` | A janela com o Gemma 3 1B |
| `make phi` | `phi-4-mini` | Terminal com o Phi-4-mini (4,4 GB). Os pesos vêm de `make phi-weights`: 7,7 GB de download e ~13 GB de disco. No Windows o programa e o `.smoe` ficam lado a lado, porque o executável passaria de 4 GiB. |
| `make phi-gui` | `phi-4-mini-gui` | A janela com o Phi-4-mini. No Windows, o mesmo par programa + `.smoe`. |
| `make stories` | `tinystories` | Historinhas em inglês, para testar se roda |
| `make all-models` | todos acima | Qwen 1.5B, Gemma, Phi e Dolphin entram só quando os pesos já estão em `models/` |

Os pesos do Qwen e do TinyStories são baixados e conferidos (SHA-256) na primeira vez. Cada atalho compila o programa
de release antes, então um só comando basta. `make help` mostra esta lista.

Os arquivos de `dist/` rodam direto: `.\dist\qwen-pt-gui.exe` no PowerShell, ou dois cliques.

### WebAssembly

O build WASI (`build/wasi/*.wasm`) existe para os testes e roda no bun, pelo host de `tests/support/`. Para conversar
no navegador, use a página (caminho 5).

## Matriz: o que roda onde

| | Windows | Linux x64 | Linux ARM64 | macOS | Termux |
|---|---|---|---|---|---|
| Chat no terminal (Release) | sim | sim | sim | sim | sim |
| Janela | Release | `make gui` (CI) | `make gui` (não testado) | `make gui` (CI) | não |
| Navegador local | testado no Chrome | não testado | não testado | não testado | não |
| `!comando` no chat (com `--shell-escape`) | sim | sim | sim | sim | sim |

- **Release:** o arquivo vem pronto.
- **`make gui` (CI):** o CI compila a janela a cada mudança, mas ela ainda não foi aberta à mão nesse sistema.
- **Phi-4-mini:** precisa de 4,4 GB de memória livres. Foi validado no Windows. Nos outros sistemas o código é o
  mesmo, mas o modelo não foi conferido.

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/execucao/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/CAMINHOS.md)
