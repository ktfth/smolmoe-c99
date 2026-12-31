# smolmoe numa janela

`smolmoe-gui` é o chat numa janela. Com modelos que oferecem chat, usa o mesmo motor de conversa do terminal e da
página web (`src/engine.c`), os mesmos padrões (menos o contexto, que aqui é 4096) e as mesmas cinco ferramentas locais:
`data_atual`, `dias_ate`, `calcular`, `converter` e `contar`. Ela escreve quase
na velocidade do terminal: 20 a 25 tokens/s com o Qwen no notebook de testes, contra 23 a 27 no terminal. Nada sai
do computador.

Com `--manuais ARQUIVO` (ou a variável `SMOLMOE_MANUAIS`), o chat recebe o verbete ou os exemplos encontrados e mostra `(manual: nome)`. Nesse modo as ferramentas ficam desligadas. Para consultar [RFCs](RFCS.md) sem modelo, use `make gui manuais-rfc` e abra `build/smolmoe-gui --manual --manuais manuais/rfc.smman`. Digite `índice` ou `RFC 9000`. Para consultar [português brasileiro](PORTUGUES-BR.md) sem modelo, use `make gui manuais-pt-br` e abra `build/smolmoe-gui --manual --manuais manuais/pt-br.smman`.

![A janela no tema escuro, respondendo "Que dia é hoje?" com a ferramenta de data](images/desktop-escuro.png)

## Abrir

| Sistema | Como |
|---|---|
| **Windows** | Baixe `qwen-pt-gui-windows-x64.exe` do Release e dê dois cliques: o programa e o Qwen estão no mesmo arquivo. Também há o `smolmoe-gui-windows-x64.exe` só com o programa, que abre um `.smoe` (veja abaixo). Os dois estão no Release desde a v0.4.0. |
| **Linux** | Compile: `sudo apt install g++ make pkg-config libglfw3-dev` (ou os pacotes equivalentes da sua distribuição) e depois `make gui`. |
| **macOS** | Compile: `brew install glfw` e depois `make gui`. |

Os passos para baixar do Release (o repositório é privado) estão em [INSTALL.md](INSTALL.md). No Windows, como o
binário não tem assinatura digital, o SmartScreen pode avisar na primeira vez: "Mais informações" e "Executar assim
mesmo".

Para abrir diretamente com os pesos locais, `make run-gui` usa o Qwen e `make run-gui gemma` usa o Gemma 3 1B. Na
primeira execução do Gemma, o Makefile baixa e converte o checkpoint; isso exige `HF_TOKEN` e o aceite dos termos do
Gemma no Hugging Face.

### De onde vem o modelo

A janela procura o modelo nesta ordem:

1. **Um arquivo na linha de comando:** `smolmoe-gui modelo.smoe`. No Windows, também vale arrastar o `.smoe` para cima
   do `.exe`.
2. **O modelo embutido no próprio executável**, como no `qwen-pt-gui`. Para montar um com outro modelo:
   `smolmoe-bundle --model ... --config ... --tokenizer ... --exe smolmoe-gui.exe --out meu-chat.exe`.
3. **Escolhido na janela:**
   - no Windows, pelo botão "Abrir modelo (.smoe)…";
   - no Linux e no macOS, digitando o caminho;
   - em todos os sistemas, arrastando o arquivo para a janela.

Servem dois formatos de modelo:
- um `.smoe` autocontido, como os do Release (`qwen2.5-0.5b-instruct-q8.smoe`);
- um `model.smoe` com `config.ini` e `tokenizer.qbp` (ou `.spb`) na mesma pasta, o formato de `models/<nome>/`
  depois de `bun scripts/fetch-models.ts`.

A janela aceita os modelos de chat e o Kimi K3 0.40B com busca local e continuação opcional. Se o arquivo for inválido ou
o modelo não tiver suporte na janela, como o TinyStories, a primeira tela mostra o motivo e permite escolher outro.

**Kimi K3 0.40B.** Gere a janela com `make kimi-k3-gui` (Q8) ou `make kimi-k3-q5-gui` (Q5).
No Windows, abra `dist/kimi-k3-0.40b-gui.exe` ou `dist/kimi-k3-0.40b-q5-gui.exe` com dois cliques.
Para usar os pesos separados, execute `make run-gui kimi-k3` ou `make run-gui kimi-k3-q5`.

Na tela inicial, clique em **Usar exemplo** e **Perguntar** para consultar o manual de TypeScript.
Para testar a geração de texto, escolha **Continuação experimental** e escreva o início de um texto.
Clique em **Continuar** ou pressione Enter. Cada envio gera até 64 tokens. Use Esc ou **Parar** para interromper.
O [modelo de teste](MODELS.md#kimi-k3-040b) não usa ferramentas nem o histórico de conversa.

Clique em **Manuais**, escreva a dúvida e pressione **Consultar** ou Enter. Experimente “Quando usar crase?”,
“HTTP/3”, “git status” ou “PostgreSQL SELECT”. A janela exibe o trecho e a fonte diretamente do catálogo,
sem gerar texto ou executar comandos. **Voltar ao Kimi** restaura o texto anterior. Os dois modos mantêm históricos
e rascunhos separados enquanto a janela está aberta. **Nova consulta** limpa as consultas recentes.
**Limpar** na janela do Kimi apaga o histórico desta tela e desvincula o documento.

Em **Biblioteca**, filtre por título, abra a obra ou clique em **Buscar nos textos** para localizar
uma expressão no acervo. Dentro do leitor, faça uma pergunta e pressione Enter. A busca compara as páginas do livro inteiro e abre a passagem junto da resposta. Use **Busca exata** para encontrar uma expressão literal. Para adicionar seu próprio documento, clique em **+ Importar** ou solte um
arquivo TXT ou Markdown na janela. Veja o [guia do leitor e da importação](BIBLIOTECA.md).

Por padrão, a janela do Kimi procura `manuais/todos.smman` na pasta do executável e depois na pasta acima dela.
O catálogo encontrado automaticamente serve para consulta direta. Sem ele, a janela oferece o manual básico
de comandos de leitura. Use `make manuais-todos` para gerar o [catálogo completo](MANUAIS.md).
Se copiar o executável para outro lugar, leve também a pasta `manuais` com o arquivo `todos.smman`,
a biblioteca e as fontes. O pacote portátil inclui os três.

Para incluir o verbete encontrado na entrada do modelo ao clicar em **Continuar**, especifique o catálogo
com `--manuais` ou `SMOLMOE_MANUAIS`. Essa opção também define a fonte do botão **Manuais**.
A continuação é experimental e pode divergir do original. Para ler o verbete fielmente, use **Consultar**.

```sh
./build/smolmoe-gui kimi-k3-q5 --manuais manuais/todos.smman
./build/smolmoe kimi-k3 --manuais manuais/pt-br.smman --prompt "Quando usar crase?" --tokens 8
```

Os [Qwen experimentais para uma CPU](MODELS.md#qwen-experimentais-para-uma-cpu) incluem dois modelos abliterated
e um para triagem de alertas de rede. O guia mostra como abrir os arquivos na janela com uma thread e contexto de
2.048 tokens.

## Usar

![A janela no tema claro: duas ferramentas e uma resposta interrompida](images/desktop-claro.png)

| Tecla ou ação | O que faz |
|---|---|
| Enter | Envia a mensagem |
| Ctrl+Enter (Cmd+Enter no macOS) | Quebra a linha |
| Esc ou o botão **Parar** | Interrompe a resposta. O que já foi escrito fica na conversa e no histórico do modelo. |
| Ctrl+N (Cmd+N no macOS) ou **Nova conversa** | Começa do zero, sem reprocessar as instruções do modelo |
| Botão direito numa mensagem | Copiar |

- **Dá para digitar enquanto o modelo responde.** Nesse meio-tempo, o Enter não envia: o texto fica no campo. O Esc
  nunca apaga o rascunho.
- **Os avisos das ferramentas** aparecem em cinza, já resumidos ("ferramenta calcular: O resultado é 34,5.").
- **A barra de baixo** mostra a velocidade da última resposta.
- **Parada no meio de uma ferramenta:** se a resposta for interrompida enquanto o modelo escreve uma chamada de
  ferramenta, a mensagem inteira sai do histórico, e a janela avisa. Assim o histórico nunca guarda uma chamada sem
  resultado.

O `!comando` do terminal não existe na janela.

Com `--manual --manuais ARQUIVO`, a consulta direta também aceita um catálogo misto sem abrir um modelo.
O catálogo pode conter exemplos de comandos que alteram arquivos. A janela só exibe os exemplos.

**Modo Manual básico (sem modelo nem catálogo)**. O botão **Modo Manual (sem modelo)** na primeira tela, ou `smolmoe-gui --manual`, abre uma conversa que responde na hora, sem pesos.

- Responde a cinco consultas de leitura: versão do kernel, versão do sistema, espaço livre, tamanho das pastas, processos por CPU ou memória.
- Cada resposta é um comando fixo, com explicação e fonte. Nada é executado.
- O mesmo roteador do terminal (`src/manual.c`) decide: pede esclarecimento quando a pergunta cabe em duas respostas, recusa pedidos de mudança e diz o escopo para o resto (README, "Modo Manual").
- **Nova conversa** limpa a conversa, e **Sair do Manual** volta à primeira tela para abrir um modelo.

### Opções

```sh
smolmoe-gui [MODELO.smoe] [--context N] [--threads N]
smolmoe-gui --manual
```

- `--manual`: abre no modo Manual, sem modelo (recusa um arquivo de modelo junto).

- `--context N`: posições do cache KV. O padrão é 4096 (o terminal usa 2048), limitado ao máximo do modelo.
- `--threads N`: threads de cálculo. O padrão são os núcleos físicos.
- `--version` e `--help` escrevem no terminal. No Windows, isso foi testado com a saída redirecionada.

| Variável de ambiente | Efeito |
|---|---|
| `SMOLMOE_GUI_THEME=claro` ou `escuro` (ou `light`, `dark`) | Força o tema. Sem ela, o Windows segue o tema escolhido para os apps; no Linux e no macOS o tema é escuro. |
| `SMOLMOE_GUI_FONT=/caminho/fonte.ttf` | Usa outra fonte TrueType. Por padrão: Segoe UI no Windows, DejaVu Sans, Noto Sans ou Liberation Sans no Linux, Arial no macOS. |
| `SMOLMOE_GUI_SCREENSHOT=arquivo.bmp` | Só no Windows: o F12 grava o próximo quadro nesse arquivo, lido direto do Direct3D, mesmo com a janela coberta ou a tela bloqueada. As imagens desta página saíram assim. |

## Construir

```sh
make gui            # build/smolmoe-gui[.exe]
make release-gui    # build/release/smolmoe-gui[.exe]: otimizado e sem símbolos
make qwen-gui       # dist/qwen-pt-gui[.exe]: a janela com o Qwen dentro (há um atalho por modelo: make help)
```

No Windows, esses comandos funcionam no PowerShell e no cmd também ([CAMINHOS.md](CAMINHOS.md#7-compilar-da-fonte)).

- **Requisitos:** um compilador C++17 (g++ ou clang++) além do C99 do resto.
  - **Windows:** o MSYS2 UCRT64 com `mingw-w64-ucrt-x86_64-gcc`, que já traz o g++ e os cabeçalhos do Direct3D 11.
  - **Linux e macOS:** a GLFW 3.3 ou mais nova e o `pkg-config` (no macOS, sem ele, o Makefile procura a GLFW do
    Homebrew).
- **Windows:** o `.exe` é sempre estático, também no build de desenvolvimento, e só depende de DLLs que vêm com o
  Windows 10 e 11, inclusive o `D3DCOMPILER_47.dll`. Com as DLLs do MinGW, a janela não abria quando outra pasta do
  PATH tinha um `libstdc++` mais antigo (erro 0xC0000139).
- **Linux e macOS:** o binário usa a GLFW e o OpenGL do sistema, e por isso ainda não vai no Release (veja os limites).

## Como funciona

| Peça | Arquivo | Papel |
|---|---|---|
| Motor | `src/engine.c` | A conversa: ferramentas, rollback de chamadas, limites de contexto e agora o "parar" (`sink.stop`). |
| Modelo para a janela | `src/desktop.c` | Abre o modelo nos três formatos, devolve como mensagem os erros esperados e resume os avisos das ferramentas. C99, testado em `tests/test_desktop.c`. |
| Sessão | `gui/session.cpp` | Uma thread de trabalho é dona do motor e atende a uma fila de pedidos. A janela lê a conversa sob um mutex e nunca trava esperando o modelo. |
| Telas | `gui/view.cpp` | Escolha do modelo, abertura, conversa e erro, em Dear ImGui. |
| Sistema | `gui/platform_win32.cpp`, `gui/platform_glfw.cpp` | Janela e desenho: Win32 + Direct3D 11, ou GLFW + OpenGL 3. Também o seletor de arquivo, arrastar e soltar, o DPI e o tema. |
| Interface gráfica | `third_party/imgui/` | Dear ImGui 1.91.9b (MIT), copiado sem mudanças. A origem e o SHA-256 estão em [THIRD_PARTY.md](../THIRD_PARTY.md). |

- **Parar sem estragar o histórico.** O motor consulta o `sink.stop` antes de cada token. Se a parada cai dentro de uma
  chamada de ferramenta, o cache KV volta ao início da mensagem. O teste prova isso: depois de uma chamada
  interrompida, a mesma pergunta recebe exatamente a resposta de uma conversa nova.
- **Erro fatal sem fechar a janela.** O runtime encerra com `die()` em erros que não deveriam acontecer, como um
  arquivo corrompido. Na janela, um gancho no `die()` estaciona a thread que falhou, e a janela mostra a mensagem com
  um botão "Fechar". Os erros esperados (arquivo que não existe, que não é modelo, modelo sem chat) nem chegam ao
  `die()`: voltam como mensagem, e dá para escolher outro arquivo.
- **Sem gastar CPU à toa.** Sem nada acontecendo, a janela dorme até chegar um evento, ou por até meio segundo (o cursor do campo pisca). Durante a abertura e as
  respostas, ela redesenha a cada quadro da tela.

## Testes

- **Automáticos** (`make test`, e no CI nos três sistemas):
  - em C: o resumo dos avisos, a leitura do resultado das ferramentas e os arquivos recusados;
  - com o Qwen: parar no meio do texto, parar no meio de uma chamada de ferramenta com o histórico intacto, e a pasta
    com `config.ini`;
  - no programa da janela: `--version`, `--help` e linha de comando inválida, que sai com erro no stderr sem abrir a
    janela.
- **Compilação:** o CI compila a janela no Windows (Win32 + Direct3D 11), no Linux (GLFW + OpenGL) e no macOS
  (GLFW + OpenGL).
- **À mão, no Windows 11, em 2026-11-07:** com mensagens do Windows enviadas por script e capturas pelo F12. Foram
  conferidos:
  - as quatro telas;
  - o chat com as três ferramentas;
  - o Esc parando a resposta e preservando o rascunho;
  - o Enter, que não envia enquanto a resposta é escrita;
  - o tema claro e o escuro;
  - o `qwen-pt-gui` abrindo o modelo embutido;
  - o arquivo recusado e o arquivo corrompido.

## Limites atuais

- **Modo Manual:**
  - Seu teste automático cobre a sessão e a linha de comando sem janela (`tests/test_gui_session.cpp`).
  - O desenho foi conferido à mão num `.app` ARM64 no macOS: a pergunta "versão do kernel no linux", digitada no teclado, mostrou `uname -r`, a explicação e a fonte. No Windows e no Linux, não foi aberto à mão.

- **Linux e macOS:** compilados no CI, mas ainda não abertos à mão, e fora do Release, porque dependem da GLFW do
  sistema.
- **Mouse e Ctrl+N não testados à mão:** a tela da máquina de teste estava bloqueada, e o Windows não entrega um
  cursor real a uma janela nessas condições. O teclado e o Esc foram testados.
- **Mudança de DPI com a janela aberta** (arrastar para outro monitor) reconstrói as fontes, mas não foi testada.
- **Acessibilidade:** o Dear ImGui desenha tudo sozinho, então leitores de tela não enxergam a janela. Para usar com
  leitor de tela, use o chat do terminal.
- **Uma conversa por janela,** que não fica salva ao fechar.
- **Depois de um erro fatal** é preciso fechar e abrir de novo.
