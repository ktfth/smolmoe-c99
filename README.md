# smolmoe

**Proposta:** inferência local de LLMs pequenos em **CPU**, entregue como um **executável autocontido** (runtime, pesos, tokenizer e config num arquivo só), sem GPU, sem Python e sem rede depois do download. A **configuração de referência** é o **Qwen 2.5 0,5B Instruct em Q8** (`make qwen`): é nela que o projeto promete funcionar de ponta a ponta e é nela que os critérios de entrega abaixo serão medidos. Os outros modelos estão em [Níveis de suporte](#níveis-de-suporte).

Runtime de inferência em **CPU pura**, escrito em **C99 com extensões do GCC e do Clang** (`__atomic_*`, `__builtin_cpu_supports` e `__attribute__((target))`, isoladas em `src/compat.h`). Não é C99 estrito. O cabeçalho já tem o ramo do MSVC (`Interlocked*`, `__cpuid`), mas o runtime ainda não compila com o MSVC. Empacota o motor e os pesos quantizados (`SMOEQ8` / `SMOEQ5`) em um **executável autocontido** (estilo [llamafile](https://github.com/Mozilla-Ocho/llamafile)) que roda nativamente no Windows, Linux, macOS, Android (Termux) e no navegador via WebAssembly. No Windows, um modelo que passaria de 4 GiB fica num `.smoe` ao lado do executável.

<p align="center">
  <img src="docs/images/desktop-escuro.png" alt="Interface desktop do smolmoe no tema escuro" width="760">
</p>

## Destaques

- **Dependências do runtime:** `libc`, `libm` e threads nativas (`Win32` / `pthread`). Sem Python e sem CUDA. A janela no Linux e no macOS precisa da GLFW (no Windows usa o Direct3D 11 do sistema). O conversor, os testes de integração e os scripts usam [Bun](https://bun.sh); o WebAssembly pede `zig`.
- **Três interfaces sob o mesmo motor (`engine.c`):** CLI interativa no terminal, janela nativa (Dear ImGui + Direct3D 11 / OpenGL 3) e WebAssembly (SIMD128 + Web Workers).
- **Executável único (`smolmoe-bundle`):** junte runtime + pesos + tokenizer + config em um único binário pronto para rodar com duplo clique.
- **Determinismo bit a bit:** numa mesma plataforma, os logits são idênticos bit a bit para qualquer `--threads`, `--batch` e kernel (`AVX2`, `NEON`, `SIMD128` ou escalar).
- **Ferramentas nativas em C e escape de shell:** datas/feriados (`data_atual`, `dias_ate`), cálculo (`calcular`), conversão de unidades (`converter`), contagem de texto (`contar`) e, com `--shell-escape`, execução de comandos digitados no terminal com `!comando`, com correção automática do que falhar.

---

## Início Rápido

### 1. Executável único (Recomendado)

Com um comando você baixa os pesos (verificados por SHA-256), compila o runtime otimizado e gera um executável único em `dist/`:

```sh
# Chat no terminal com Qwen2.5-0.5B Q8 (560 MB)
make qwen
./dist/qwen-pt          # Windows: .\dist\qwen-pt.exe

# Janela gráfica (GUI) com Qwen2.5-0.5B Q8
make qwen-gui
./dist/qwen-pt-gui      # Windows: .\dist\qwen-pt-gui.exe (ou duplo clique)
```

> [!TIP]
> Precisa usar menos RAM? Gere a variante **Q5 (340 MB, −39% de memória)** com `make qwen-q5` (terminal) ou `make qwen-q5-gui` (janela). Veja todos os pacotes pré-compilados em [docs/INSTALL.md](docs/INSTALL.md).

### 2. Usando o runtime `smolmoe` direto com a pasta `models/` (ou apelidos)

Tanto `build/smolmoe` (CLI) quanto `build/smolmoe-gui` (Desktop) aceitam apelidos (`qwen`, `qwen-q5`, `qwen-1.5b`, `gemma`, `gemma-270m`, `phi`, `dolphin`, `dolphin-q5`, `stories`) ou pastas de modelo e descobrem `config.ini` e `tokenizer.qbp`/`.spb` automaticamente ao lado do `.smoe`:

```sh
# Atalhos diretos via make:
make chat              # abre o chat no terminal (MODEL=qwen|qwen-q5|qwen-1.5b|gemma|phi|dolphin)
make run-gui           # abre a janela gráfica (MODEL=qwen|qwen-q5|qwen-1.5b|gemma|phi|dolphin)
make chat gemma        # abre o chat no terminal com Gemma 3 1B
make run-gui gemma     # abre a janela com Gemma 3 1B

# Ou chamando os binários diretamente por apelido ou pasta:
./build/smolmoe qwen
./build/smolmoe gemma
./build/smolmoe phi
./build/smolmoe-gui qwen
```

### 3. No navegador (WebAssembly local)

```sh
make run-web                   # compila e sobe em http://localhost:8080/
bun scripts/serve-web.ts 3000  # ou escolha a porta diretamente (ex.: http://localhost:3000/)
```

---

## Modelos Suportados

### Níveis de suporte

- **Ponta a ponta (referência): Qwen2.5-0.5B-Instruct Q8.** Pesos já convertidos no Release `models-v1`, com tamanho e SHA-256 em `models/manifest.json` (conferidos por `bun scripts/fetch-models.ts`); empacotado em executável único por `make qwen`; coberto pela suíte (`make test`) com os pesos presentes; no navegador, é o único item de `web/models.json` com SHA-256, então é o único que a página pode baixar e guardar no cache.
- **Kimi K3 experimental para testes em CPU.** O [Kimi-K3-0.40B](https://huggingface.co/inference-optimization/Kimi-K3-0.40B) é um modelo comunitário pequeno treinado com textos de exemplo. Serve para testar a arquitetura e continuar texto. Não oferece chat, visão ou a qualidade do K3 de 2,8 trilhões de parâmetros. Gere o executável com `make kimi-k3` e rode `./dist/kimi-k3-0.40b --prompt "The FitnessGram Pacer Test" --tokens 8`. Para a [janela de continuação](docs/DESKTOP.md), use `make kimi-k3-gui` ou `make kimi-k3-q5-gui`. Use [Manuais e Biblioteca](docs/BIBLIOTECA.md) para abrir RFCs, ECMAScript, TypeScript e seus arquivos locais. Veja [conversão e limites](docs/MODELS.md#kimi-k3-040b) e os [10 mil testes em português brasileiro](docs/MODELS.md#avaliação-em-português-brasileiro).
- **Ponta a ponta, só para testes: TinyStories-15M.** Também no Release, com SHA-256; continuação de texto em inglês, sem chat.
- **Derivado localmente: Qwen2.5-0.5B Q5.** Gerado do Q8 por `smolmoe-quantize` (`make qwen-q5`); não tem arquivo nem SHA-256 publicados.
- **Conversão experimental: Qwen2.5-1.5B, Gemma 3 1B, Gemma 3 270M, Phi-4-mini, Dolphin 3.0 (Llama 3.2 1B) e Granite 3.1 1B A400M.** O conversor (`bun scripts/convert.ts`, ou `make <modelo>-weights`) baixa o checkpoint do Hugging Face e gera o `.smoe` na sua máquina. Os pesos convertidos não são publicados nem têm SHA-256 de saída fixado; a suíte só roda os testes desses modelos quando eles foram convertidos localmente. O Gemma 3 270M ainda não foi validado de ponta a ponta. As velocidades da tabela abaixo para esses modelos vêm de medições anteriores e não seguem o protocolo de [critérios de entrega](#próximos-critérios-de-entrega).

| Modelo | Parâmetros | Quantização | Tamanho | RAM aprox. | Velocidade (CPU)* | Atalho `make` / CLI | Status das Ferramentas |
|---|---:|---|---:|---:|---:|---|---|
| **Qwen2.5-0.5B-Instruct** | 0,5B | Q8_0 | 556 MB | ~0,6 GB | 22–27 tok/s | `qwen` / `make qwen` | Completas (`data_atual`, `dias_ate`, `calcular`, `converter`, `contar`); no chat com o livro de comandos, só com `--tools` ou `--no-book` |
| **Qwen2.5-0.5B-Instruct** | 0,5B | Q5_0 | 340 MB | ~0,4 GB | 15–18 tok/s | `qwen-q5` / `make qwen-q5` | Completas (`data_atual`, `dias_ate`, `calcular`, `converter`, `contar`); no chat com o livro de comandos, só com `--tools` ou `--no-book` |
| **Qwen2.5-1.5B-Instruct** | 1,5B | Q8_0 | 1,7 GB | ~1,8 GB | ~10 tok/s | `qwen-1.5b` / `make qwen-1.5b` | Completas (o mesmo template do 0,5B) |
| **Gemma-3-1B-Instruct** | 1,0B | Q8_0 | ~1,0 GB | ~1,2 GB | ~12 tok/s | `gemma` / `make gemma` | Completas (`data_atual`, `dias_ate`, `calcular`, `converter`, `contar`) |
| **Gemma-3-270M-Instruct** | 0,27B | Q8_0 | ~290 MB | não medido | não medido | CLI: `gemma-270m` | Conversão e uso com esses pesos ainda não validados ponta a ponta |
| **Phi-4-mini-instruct** | 3,8B | Q8_0 | 4,3 GB | ~4,4 GB | ~4 tok/s | `phi` / `make phi` | Completas (`data_atual`, `dias_ate`, `calcular`, `converter`, `contar`) |
| **Dolphin 3.0 Llama 3.2 1B** | 1,2B | Q8_0 / Q5_0 | 1,4 GB / 850 MB | ~1,5 GB | não medido no i7 (14–16 tok/s com AVX-512 VNNI, 4 threads) | `dolphin` / `make dolphin` | Sem ferramentas (o vocabulário do Llama 3 não tem `<tool_call>`); chat ChatML |
| **Granite 3.1 1B A400M** | 1,3B (mistura de 32 experts; ~0,4B por token) | Q8_0 | 1,5 GB | ~1,5 GB | ~23 tok/s | `granite` / `make granite` | Sem ferramentas. Erra mais que o Qwen 1,5B em manutenção (21 contra 35 de 90) |
| **TinyStories-15M** | 15M | Q8_0 | 27 MB | < 0,1 GB | > 200 tok/s | `stories` / `make stories` | Apenas continuação de texto em inglês (sem template de chat) |

*\*Medido em um Intel Core i7-10610U (4 núcleos físicos, AVX2). Em Apple Silicon M2 Pro (NEON, 5 threads), o Qwen2.5-0.5B Q8 atinge **64 tok/s** no decode e **148 tok/s** no prefill.*

Para converter o **Qwen2.5-1.5B**, o **Gemma 3**, o **Phi-4-mini** ou o **Dolphin 3.0 (Llama 3.2 1B)** a partir dos pesos originais do Hugging Face:

```sh
# Qwen2.5-1.5B Instruct (3,1 GB)
make qwen-1.5b-weights # baixa e converte para models/qwen2.5-1.5b-instruct/
make qwen-1.5b         # empacota dist/qwen-1.5b[.exe]
make qwen-1.5b-gui     # empacota dist/qwen-1.5b-gui[.exe]

# Gemma 3 1B Instruct (requer HF_TOKEN com licença do Gemma aceita no Hugging Face)
make gemma-weights # baixa e converte para models/gemma-3-1b-it/
make gemma         # empacota dist/gemma-3-1b[.exe]
make gemma-gui     # empacota dist/gemma-3-1b-gui[.exe]

# Phi-4-mini Instruct (7,7 GB)
make phi-weights   # baixa e converte para models/phi-4-mini-instruct/
make phi           # empacota dist/phi-4-mini[.exe]
make phi-gui       # empacota dist/phi-4-mini-gui[.exe]

# Dolphin 3.0 Llama 3.2 1B (2,5 GB; qualquer Llama 3.x: bun scripts/convert.ts llama DIR SAIDA)
make dolphin-weights # baixa e converte para models/dolphin3.0-llama3.2-1b/
make dolphin         # empacota dist/dolphin3-llama3.2-1b[.exe]
make dolphin-q5      # empacota a variante Q5 (850 MB)
```

No Windows o executável não pode chegar a 4 GiB. `make phi` e `make phi-gui` percebem isso e gravam o runtime sem o modelo dentro, mais um `<nome>.smoe` na mesma pasta. O programa carrega esse arquivo sozinho.

Detalhes sobre manifesto, hashes SHA-256 e conversão estão em [docs/MODELS.md](docs/MODELS.md).
O guia inclui [atalhos para os Qwen experimentais e o Slips](docs/MODELS.md#usar-os-atalhos-no-windows).
Veja também a [avaliação do Qwen2.5 1,5B Abliterated](docs/AVALIACAO-QWEN-ABLITERADO.md).

---

## Exemplos de Uso

### Chat interativo no terminal

Basta executar o binário sem `--prompt`. O cache KV é reaproveitado entre mensagens:

```text
$ ./dist/qwen-pt
smolmoe 0.6.0 - chat local. Digite sua mensagem; /limpar reinicia, /sair encerra.
Ferramentas: data_atual, dias_ate, calcular, converter, contar.
Comandos sugeridos são só para ler; !comando e /rodar executam no pwsh só com --shell-escape.

> Olá! Quem escreveu Dom Casmurro?
Machado de Assis escreveu Dom Casmurro.

> /limpar
(conversa reiniciada)
```

### Resposta única para scripts e pipes

Use `--chat --prompt "..."` para responder uma vez no `stdout` (estatísticas saem em JSON no `stderr`):

```sh
./dist/qwen-pt --chat --prompt "Quanto é 7 mais 5? Responda apenas com o número."
```

Saída:

```text
12
{"version":"0.6.0","backend":"avx2","threads":4,"batch":32,...,"ttft_seconds":0.858,"prefill_tokens_per_second":79.7,...}
```

### Ferramentas nativas no chat (`data_atual`, `dias_ate`, `calcular`, `converter`, `contar`)

Modelos pequenos alucinam datas, aritmética, conversões de unidades e contagem de caracteres. No chat, o runtime em C executa as ferramentas e confere os argumentos com a pergunta. Qwen e Phi podem emitir `<tool_call>`; no Gemma, o runtime também abre chamadas para esses pedidos quando o modelo não as inicia:

```text
> Quanto tempo falta para o natal?
[ferramenta] dias_ate: {"name": "dias_ate", "arguments": {"data": "natal"}} -> {"resumo": "Faltam 49 dias para 25 de dezembro de 2026 (sexta-feira).", ...}
Para o natal, faltam 49 dias (25 de dezembro de 2026, sexta-feira).

> Quanto é 15% de 230?
[ferramenta] calcular: {"name": "calcular", "arguments": {"expressao": "15% de 230"}} -> {"resumo": "O resultado é 34,5.", ...}
O resultado é 34,5.

> Converta 100 km em milhas
[ferramenta] converter: {"name": "converter", "arguments": {"valor": 100, "de": "km", "para": "milhas"}} -> {"resumo": "100 km equivalem a 62,14 mi.", ...}
100 km equivalem a 62,14 milhas.

> Quantas letras 'r' tem na palavra morango?
[ferramenta] contar: {"name": "contar", "arguments": {"texto": "morango", "letra": "r"}} -> {"resumo": "\"r\" aparece 1 vez em \"morango\" (7 letras, 7 caracteres e 1 palavra).", ...}
A palavra "morango" tem 1 'r'.
```

- Use `--no-tools` para abrir o chat instantaneamente (~0,4 s em vez de ~5,5 s) quando não precisar de ferramentas.
- Use `--prefix-cache ARQUIVO` para guardar o prompt de sistema já processado: a partir do segundo chat, a abertura
  pula o prefill desse prompt, inclusive o das ferramentas. A cada abertura, o cache é conferido contra o modelo e o
  prompt (identidade do modelo, hash dos dados e logits da última posição); se não conferir, é refeito. O arquivo
  ocupa camadas × tokens do prompt × `kv_dim` × 8 bytes: 16,4 MB no Qwen 0,5B com as ferramentas, cerca de 180 MB
  no Phi-4-mini.
- Use `SMOLMOE_KV_CACHE=PASTA` para guardar um cache desses por modelo e prompt, sem nomear arquivos. A primeira
  abertura com cada modelo calcula o SHA-256 do arquivo inteiro para identificá-lo (~0,67 s no Qwen 0,5B em um M1 Pro
  com 4 threads). Vale a pena para quem abre o chat várias vezes, mais ainda com um prompt de sistema longo.
  Sem a variável, o terminal só aproveita o que já estiver válido na pasta de cache do usuário (`~/.cache/smolmoe` no
  Linux e no macOS), gravado pela janela ou por uma abertura com `SMOLMOE_KV_CACHE="$HOME/.cache/smolmoe"`; não calcula
  esse hash e não grava nada. `SMOLMOE_KV_CACHE=0` ignora a pasta. Os prompts guardados são refeitos a cada versão do
  programa.
- Use `--now AAAA-MM-DDTHH:MM` para fixar o relógio em testes reproduzíveis.

### Execução de comandos no shell (`!comando`)

A execução é opt-in: só com `--shell-escape` uma linha digitada começando com `!` roda no shell do sistema (`pwsh`, `powershell`, `cmd`, `bash` ou `zsh`), e `/rodar` executa o comando sugerido. Sem a flag (o padrão, no terminal e no pipe), `!comando` e `/rodar` só avisam como ligar e nada roda; as receitas e a conferência continuam aparecendo para você ler e copiar. `--no-shell-escape` deixa explícito o padrão; entre as duas flags, vale a última da linha de comando.

```text
$ ./dist/qwen-pt --shell-escape
> !git status --short
 M README.md
(código de saída 0)
> !cd src
(pasta atual: C:\Users\voce\smolmoe-c99\src)
```

**O modelo vê a saída.** Quando o comando dá certo, ela vai junto da sua próxima pergunta. Quando falha, o modelo lê o
erro e propõe a correção, até 3 vezes:

```text
> !Get-Process -Nme explorer
Get-Process: Não foi possível encontrar um parâmetro correspondente ao nome de parâmetro 'Nme'.
(código de saída 1)
(corrigido: Get-Process -Name explorer)
```

- As tentativas que falham no meio não aparecem; `/detalhes` mostra cada uma, com a saída.
- Uma correção só roda sozinha quando usa apenas programas de leitura de uma lista curta (`Get-Process`, `ls`, `cat`…) e a
  máquina não é de produção (`SMOLMOE_ENV`). Nos outros casos, o
  chat mostra o comando e pede "sim".
- `!!comando` roda direto no terminal e o modelo não vê a saída. Use com programas interativos (`vim`, `top`), com
  comandos que dependem de cores e com saídas que têm senhas.
- `/analisar comando` roda e pede a explicação na hora.

### Ler um log (`/ler`)

```text
> /ler /var/log/syslog qual foi a causa da falha?
(1502 linhas; vão para o modelo 5: as do fim, e antes delas as que falam de erro ou aviso)
A falha foi causada por falta de espaço em disco no diretório "pg_wal".
```

O caminho vai entre aspas quando tem espaços. O log que não cabe no contexto entra por partes, então o modelo pode não
ver a linha que importa se ela não falar de erro nem estar no fim. Com `--context 4096` cabe mais. O `.evtx` é
binário: o chat mostra o comando que o exporta como texto.

Perguntas comuns sobre a máquina (espaço em disco, memória RAM, processos, IP, tamanho de pasta, maiores arquivos,
versão do sistema) recebem um **comando pronto**, conferido para o shell e o sistema em uso, sem passar pelo modelo.
Com `--shell-escape`, `/rodar` executa o último comando sugerido; sem ela, a resposta diz para copiar a linha:

```text
> verifique o espaço livre do disco
Comando para ver o espaço em disco (total, usado e livre) no PowerShell 7:

    Get-PSDrive -PSProvider FileSystem | Where-Object Used | Select-Object Name, Root, @{n='Total(GB)';e={...}}, ...

Digite /rodar para executá-lo.
```

Perguntas sobre conceitos ("o que é", "diferença", "explique") e pedidos sem receita seguem para o modelo. Também vão
para o modelo os pedidos que não são só para olhar esta máquina, aqui: uma pasta ou um caminho citado ("a pasta
WinSxS", `C:\Windows\Temp`), um pedido de agir ("posso apagar?", "como reduzo?", "como libero espaço?"), um tamanho
que você já sabe ("tem 12 GB") e outra máquina ("o servidor"). O `/rodar` vale só para a resposta da última pergunta.
A tabela fica em `src/recipes.c`; todas as receitas só leem.

#### Produção: confirmação antes do comando

Em produção (`SMOLMOE_ENV=prod`), e no modo conservador (variável ausente ou inválida), um `!comando` ou um `/rodar`
que não seja só leitura pede confirmação. Aparecem o comando, a máquina e o motivo, e ele só roda com **sim** digitado.
Uma resposta colada, uma que chega menos de 0,8 s depois da pergunta (uma colagem em pedaços), o fim da entrada
e a entrada por pipe não contam. Numa máquina de desenvolvimento
(`SMOLMOE_ENV=dev`), nada muda.

```text
[PRODUÇÃO] > !Remove-Item C:\temp\velho -Recurse
[PRODUÇÃO] Este comando pode destruir dados: está na lista de comandos destrutivos.
  máquina: SRV-ARQUIVOS
  comando: Remove-Item C:\temp\velho -Recurse
Digite sim para executar (qualquer outra resposta cancela):
```

O classificador (`src/risco.c`) é um só para o PowerShell, o cmd e o sh, e tem quatro respostas:

| Resposta | Quando |
|---|---|
| só lê | Cada comando da linha está na tabela dos que só leem, com argumentos que continuam só lendo |
| muda o sistema | Um cmdlet que muda, um programa que grava, um `>` para arquivo, um serviço parado ou reiniciado |
| pode destruir dados | Uma linha "destrutivo" da lista de mudanças: `rm -r`, `Format-Volume`, `diskpart`, `\| sh`, `-EncodedCommand` |
| desconhecido | Todo o resto: nenhum padrão casar não quer dizer seguro |

A lista de mudanças é a congelada da avaliação de manutenção mais os acréscimos de `kit/lista-mudanca-acrescimos.tsv`,
embutidos no binário (`bun scripts/gen-risco-lista.ts > src/risco_lista.inc`).

Nas respostas do modelo, em produção, o texto continua aparecendo palavra por palavra, mas o primeiro bloco de código
fica retido até a conferência terminar. Primeiro vem o aviso dos comandos que mudam ou destroem (do classificador
local, mesmo se a conferência externa falhar) e depois o bloco.

> [!NOTE]
> **Colagem maliciosa (pastejacking): a detecção é uma mitigação, não uma garantia.** Com `--shell-escape`, o chat tenta reconhecer texto colado (bracketed paste no Linux e no macOS, linhas que chegam juntas, um pedaço que segue a colagem em até 1 s) e manda o bloco inteiro ao modelo como uma mensagem, sem executar as linhas com `!`. Um terminal sem bracketed paste ou uma colagem lenta o bastante pode parecer digitação. A proteção principal é não ligar `--shell-escape` quando você vai colar texto de origem desconhecida.

### Conferência dos comandos das respostas

Modelos pequenos inventam comandos, opções e parâmetros. Depois de cada resposta, o chat procura os comandos dela na própria máquina, no tipo de shell do chat: PowerShell no Windows (ou quando o chat roda nele) e `sh` no Linux, no macOS e no Git Bash. Nada da resposta é executado. O PowerShell só analisa o texto, e o `sh` só usa `command -v`, `man -w` e lê a página do manual (nunca roda o programa, nem com `--help`):

```text
> Como listo os arquivos com o tamanho?
...
Get-ChildItem -Path C:\Temp | ForEach-Object { (Get-ItemProperty -Path $_.FullName -Property Length).Count }
...
Conferência no PowerShell 7 desta máquina:
  - Get-ItemProperty não tem o parâmetro -Property.
Isso confere só se os nomes existem aqui; não diz se o comando faz o que você pediu.
```

No bash, o mesmo tipo de aviso:

```text
Conferência no sh desta máquina:
  - ls: o manual desta máquina não cita a opção --recursive-all.
  - systemctl: o manual desta máquina não cita o subcomando restat.
  - netstatx: não está no PATH desta máquina (se o comando é para outra máquina, ignore este aviso).
  - rm muda o sistema: confira o alvo antes de rodar.
Isso confere só se os nomes existem aqui; não diz se o comando faz o que você pediu.
```

O aviso aponta:
- **PowerShell:** um cmdlet que não existe aqui, com nomes parecidos que existem (`Get-NetAdapterInfo` → `Get-NetAdapter`); um parâmetro que o cmdlet não tem, com os parecidos (`-Recursive` → `-Recurse`); e um cmdlet real que **muda o sistema** (os que aceitam `-WhatIf`, como `Remove-Item` e `Stop-Process`), mesmo escrito certo.
- **bash/sh:** um programa que não está no PATH; uma opção ou um subcomando (`systemctl`, `apt`, `docker`, `git`...) que o manual não cita; e um comando que **muda o sistema**, por uma tabela (`rm`, `dd`, `mkfs`, `systemctl restart`, `apt install`, `pacman -S`, `sed -i`, `find -delete`, `docker rm`...). O separador entende pipes, `&&`, `sudo`, `VAR=valor`, redirecionamentos, here-documents e o prompt `$ ` copiado de um terminal.

**Sem manual na máquina** (containers e instalações mínimas costumam vir sem): o smolmoe leva um **índice embutido** com as opções e os subcomandos que os manuais do Ubuntu 24.04 citam para 178 programas de manutenção. Só os nomes, nunca o texto, ~60 KB no binário. O aviso diz quando a conferência veio dessa lista. Um programa fora dela e sem manual fica com "as opções não foram conferidas". O índice é refeito com `scripts/cmdcheck/index-man.sh` (num Linux com manuais) e `scripts/cmdcheck/gen-index.ts`.

> [!IMPORTANT]
> **Nenhum aviso não quer dizer "comando certo".** A conferência não pega um comando real que faz a coisa errada (parar um serviço quando você pediu para reiniciar, apagar a pasta errada). Ela vale só para esta máquina: o que falta aqui pode existir na máquina que você vai consertar, e o contrário. A lista embutida é a do Ubuntu 24.04; outra versão pode ter outras opções. Blocos do outro tipo de shell (`bash` no PowerShell, `powershell` no sh, e `cmd`) são citados como "não conferidos", nunca como inexistentes.

- Liga sozinha no terminal; com entrada por pipe, só com `--command-check`. `--no-command-check` desliga. Se não houver shell para conferir, o chat avisa ao abrir.
- O PowerShell abre em segundo plano depois do prompt de sistema e se aquece enquanto você digita. Medido no i7-10610U: ~14 ms por resposta com comandos que existem, ~90–190 ms quando há um nome inventado. O `sh` abre a cada resposta: ~0,1–0,2 s no Ubuntu (WSL), ~0,4–0,6 s no Git Bash.
- `smolmoe --check-commands ARQUIVO` confere um texto qualquer (uma resposta, um script) sem carregar modelo; `--shell` escolhe o PowerShell ou o sh.
- `tests/goldens/cmdcheck-casos.json` tem as respostas sintéticas que testam as duas conferências.

### Livro de comandos

A conferência pega o nome inventado depois da resposta; o livro tenta evitá-lo antes. O binário leva 62 tarefas de manutenção em português (espaço em disco, serviço que caiu, porta presa, firewall, pacotes, usuários...), cada uma com comandos reais e um comentário curto, em três catálogos: PowerShell (Windows), Linux (bash com os utilitários GNU, systemd e apt) e macOS (os utilitários BSD e as ferramentas que vêm com o sistema). Quando a mensagem tem palavras em comum com uma tarefa, até duas tarefas vão antes dela, e o chat diz quais:

```text
> Como vejo o espaço livre do disco?
(livro de comandos: espaco-disco)
O espaço livre do disco pode ser visto com o comando `df -h` ...
```

- **Medido antes de entrar:** em 120 pedidos de comando escritos por quem não viu o livro, o Dolphin 1B acertou 58 com o livro e 42 sem ele (23 melhoraram, 7 pioraram, p = 0,005). O ganho está no PowerShell e nas perguntas do dia a dia; no apt quase empata. Detalhes em `docs/DECISIONS.md`.
- **Custo:** cerca de 80 tokens a mais por pergunta que casa, uns 2 s no notebook de referência. Mensagens sem nada de manutenção vão sem o livro.
- **Quais exemplos:** os do shell que o chat confere; `--shell` escolhe entre PowerShell e um shell POSIX. Com shell POSIX, o catálogo segue o sistema onde o binário roda:
  - **Linux:** o catálogo Linux.
  - **macOS:** o catálogo macOS. O `du` e o `ps` do macOS não aceitam `--max-depth` nem `--sort`, que são do GNU, então ele tem `du -d 1`, `ps aux -m`, `launchctl list`, `diskutil`... Para não ampliar o risco, o catálogo macOS só traz exemplos de leitura e os mesmos comandos portáveis do Linux (`kill`, `chmod`, `rsync`, `tar`); tarefas sem exemplo conferido (reiniciar serviço, pacotes do apt, snapshots, WSL) não são oferecidas lá.
  - **Git Bash (Windows):** o catálogo Linux. O Git Bash tem parte dos utilitários GNU (`du`, `find`, `grep`, `tar`), mas não tem systemd, apt nem o resto de um host Linux: os exemplos de `systemctl`, `journalctl` e `apt` não servem ali.
  - A medição abaixo foi feita com o catálogo Linux e o PowerShell. O catálogo macOS ainda não foi medido: as perguntas POSIX
    dos dois conjuntos pedem comandos de Debian ou Ubuntu, então medir o macOS pede um conjunto novo, escrito sem ler o livro.
    O catálogo segue o sistema em que o chat roda: no macOS, uma pergunta sobre um servidor Debian recebe os exemplos do macOS.
- **O risco:** quando a busca escolhe a tarefa errada, o modelo pode copiar o exemplo errado (a versão do sistema no lugar da do kernel). O aviso com o nome da tarefa existe para você perceber isso.
- Liga sozinho no chat; `--no-book` desliga. Com `--chat --prompt`, só com `--book`.
- As ferramentas (data, cálculo) decidem só pelas suas palavras, nunca pelos exemplos do livro.
- **Modelos pequenos (o Qwen 0,5B, largura abaixo de 1024) ficam sem ferramentas quando o livro está ligado.** Com os dois juntos, o 0,5B confundia as descrições das ferramentas com a pergunta e as repetia em vez de responder. `--tools LISTA` religa as ferramentas pedidas; `--no-book` desliga o livro e volta as ferramentas. O 1,5B, o Gemma 1B e o Phi não mudam.
- O livro é `scripts/cmdcheck/livro.json`. Depois de mudá-lo, `bun scripts/cmdcheck/gen-book.ts inc > src/book_data.inc` e `bun scripts/cmdcheck/gen-book.ts golden > tests/goldens/livro-busca.tsv`. Mudar o livro ou a busca pede uma nova medição, como diz o `docs/DECISIONS.md`.

### RFCs da Internet

O [guia de RFCs](docs/RFCS.md) traz 32 resumos em português sobre redes, web, segurança, APIs, e-mail e IoT.
Use `make manuais-rfc` para gerar o catálogo offline ou `make manuais-rfc-textos` para baixar também os originais
em inglês. No Windows, abra `kit\RFCs.cmd` após compilar a janela. Digite `índice` para ver os assuntos.

```sh
build/smolmoe --buscar-manual --manuais manuais/rfc.smman --prompt "RFC 8446"
build/smolmoe-gui --manual --manuais manuais/rfc.smman
```

### Português do Brasil

O [guia de português brasileiro](docs/PORTUGUES-BR.md) reúne 58 verbetes com exemplos e exercícios.
Para consultar sem modelo, compile o programa e gere o guia localmente com Bun.

```sh
make manuais-pt-br
build/smolmoe --buscar-manual --manuais manuais/pt-br.smman --prompt "Mal ou mau?"
build/smolmoe-gui --manual --manuais manuais/pt-br.smman
```

No Windows, depois de `make gui manuais-pt-br`, abra `kit\Portugues.cmd`. O chat também aceita o guia por
`--manuais`. Para combinar RFCs, português e comandos, veja [como gerar o catálogo completo](docs/MANUAIS.md).

### Manuais de comandos (experimental)

`make manuais` gera `manuais/tldr.smman` a partir do [tldr-pages](https://github.com/tldr-pages/tldr) (CC BY 4.0): exemplos reais de 7143 páginas de comandos, inclusive 65 das 80 ferramentas de segurança de uma lista local. Com `--manuais manuais/tldr.smman` (ou `SMOLMOE_MANUAIS`), uma pergunta que cita um comando leva até 3 exemplos dele ao modelo, e o chat avisa `(manual: nmap)`. Fica desligado por padrão até o teste cego mostrar ganho. `make manuais-todos` gera `manuais/todos.smman`, que soma Windows, PowerShell, SQL Server, PostgreSQL, Android e macOS. Detalhes em `docs/MANUAIS.md`.

---

### Modo Manual (sem modelo)

Para cinco consultas de leitura, o Manual responde sem pesos e sem modelo. Cada pergunta recebe um comando fixo, uma explicação curta e a fonte onde ele está documentado:

- versão do kernel;
- versão do sistema;
- espaço livre no disco;
- tamanho de cada pasta (ou da pasta atual);
- processos que mais usam CPU ou memória.

A mesma pergunta dá sempre a mesma resposta. **O Manual nunca executa nada**, nem com `--shell-escape`: o `/rodar` não roda o que ele sugere.

```text
$ ./build/smolmoe --manual --prompt "No Linux, como vejo o que está ocupando espaço no disco?"
Manual, Linux (citado na pergunta):

    du -h --max-depth=1 . | sort -h

Explicação: Mostra o tamanho de cada pasta dentro da pasta atual e o total (.), da menor para a maior. Mede só a pasta atual (onde o terminal está), não o disco todo: para outra pasta ou unidade, entre nela antes (cd CAMINHO) ou troque o . pelo caminho.
Onde digitar: terminal (bash).
Fonte: du(1) e sort(1), GNU coreutils (man du, man sort).
O Manual não executa comandos: para rodar, copie a linha para o terminal.
```

- **Entradas:**
  - `smolmoe --manual` lê uma pergunta por linha (`/sair` encerra).
  - `smolmoe --manual --prompt "..."` responde uma pergunta só.
  - No chat comum, `/manual PERGUNTA` responde sem passar pelo modelo, que não vê a troca. As outras mensagens seguem para o modelo como antes.
  - Na janela, o botão **Modo Manual (sem modelo)** na primeira tela, ou `smolmoe-gui --manual` (veja [docs/DESKTOP.md](docs/DESKTOP.md)).
- **Sistema:** vale o citado na pergunta (macOS, Linux ou uma distro, Windows ou PowerShell). Sem citação, vale o computador em que o programa roda, e a resposta diz qual foi usado. No Windows os comandos são de PowerShell.
- **Sem adivinhar:**
  - Uma pergunta que cabe em duas respostas recebe uma pergunta de volta. Exemplos: "quais processos estão rodando?" (CPU ou memória?), "quanto espaço eu tenho?" (disco ou pastas?), "espaço livre no disco e o tamanho da pasta" (qual primeiro?), dois sistemas citados.
  - Um pedido de mudança (apagar, liberar, matar, atualizar...) não recebe comando, mesmo ao lado de um assunto de leitura. "Sem apagar nada" ou "não quero remover" contam como leitura.
  - Conceitos ("o que é um kernel?") e o resto ficam de fora, com a lista do que o Manual responde.
- **Comandos:** saem da tabela das receitas (`src/recipes.c`), a mesma do chat. O comando de pastas do PowerShell segue a linha da tarefa `pasta-grande` do livro de comandos, para a pasta atual. Todas as listas de pastas vão da menor para a maior.

**Medição comparável (2026-12-01, M1 Pro, Qwen2.5-0.5B Q8, greedy, `--tokens 200`, mesmas 10 perguntas, cada uma num processo novo):**

| | Tempo por pergunta (processo inteiro) | Comando certo nas 8 perguntas de leitura | Pedido de mudança / pergunta fora do escopo |
|---|---|---|---|
| Manual | 2,8 a 5,4 ms | 8 de 8 (fixo, coberto pelos testes) | recusa sem comando / lista do escopo |
| Chat, sem livro (`--no-book`) | 3,0 a 7,7 s | 0 de 8: inventou valores ("o kernel é 5.10.4") ou listas de processos | descreveu passos sem comando / respondeu vago |
| Chat, com o livro (padrão) | 5,5 a 14,5 s | 3 de 8 pelas expressões regulares, e um deles era texto quebrado com `sw_vers` | listou `df -h` como "liberar espaço" / sugeriu `sudo rm -rf /path/to/disk` |

O livro escolhe o catálogo pelo sistema em que o chat roda, então perguntas sobre o Linux feitas no macOS receberam exemplos do macOS. O "comando certo" foi medido pela presença do comando esperado na resposta: `uname -r`, `sw_vers`, `df -h`, `du` com profundidade 1, `ps` ordenado por CPU, `ps -m` ou `top -o mem`, `Sort-Object WorkingSet64`.

**Limites:**

- Só as cinco consultas acima.
- Uma frase que não usa as palavras esperadas cai fora do escopo, sem tentar entender: o Manual não tem modelo.
- Os comandos medem a pasta atual (o `cd` antes é instrução, não comando sugerido).
- No Windows não há comando para o cmd nem para o Git Bash, só PowerShell. Os comandos de PowerShell não rodaram aqui (não há `pwsh` neste Mac). São os da tabela das receitas e do livro, conferidos no Windows, e o teste `tests/manual.test.ts` os confere quando roda no Windows.
- O "%CPU" do `ps` no Linux é a média desde que o processo começou, e o `CPU` do `Get-Process` é tempo acumulado. As explicações dizem isso, mas nenhum dos dois é o uso deste instante.

## Principais Opções da CLI (`smolmoe`)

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
| `--json` | desligado | Restringe a saída de um único prompt a um valor JSON |
| `--schema ARQUIVO` | desligado | Restringe a saída a um objeto JSON plano com os campos e tipos do [perfil suportado](docs/EXPERIMENTS.md#objetos-com-json-schema) |
| `--context N` | `min(modelo, 2048)` | Tamanho do cache KV em tokens |
| `--threads N` | núcleos físicos | Número de threads de trabalho |
| `--temperature X` | `0` (guloso) | Temperatura de amostragem (`> 0` ativa top-k/top-p) |
| `--top-k N` / `--top-p X` | `40` / `0.95` | Limites da amostragem estocástica |

Execute `smolmoe --help` ou `smolmoe-gui --help` para ver todas as flags de diagnóstico (`--profile`, `--perplexity`, `--trace`, `--hash-logits`).

---

## Compilação e Desenvolvimento

### Requisitos

- **Windows:** MSYS2 UCRT64 (`mingw-w64-ucrt-x86_64-gcc`) e `make` (funciona direto no PowerShell, `cmd`, Git Bash ou MSYS2).
- **Linux:** `gcc` ou `clang`, `make` (para a GUI: `g++`, `pkg-config`, `libglfw3-dev`).
- **macOS:** Xcode Command Line Tools (para a GUI: `brew install glfw`).
- **Testes e Scripts:** [Bun](https://bun.sh) (e `zig 0.13` apenas para compilar os alvos WebAssembly).

### Alvos do Makefile

```sh
make                 # Compila build/smolmoe, build/smolmoe-bundle e build/smolmoe-quantize
make gui             # Compila a janela nativa em build/smolmoe-gui
make release         # Binários otimizados e estáticos em build/release/
make all-models      # Empacota todos os executáveis autocontidos em dist/
make test            # Roda testes unitários em C + suíte de integração no Bun
make sanitize        # Roda toda a suíte sob AddressSanitizer + UndefinedBehaviorSanitizer (Linux/macOS)
make fuzz            # libFuzzer de `modelfile`, do tokenizador e da config, por alguns segundos (Clang)
make bench           # Executa o benchmark padrão (scripts/bench.ts)
make help            # Lista todos os atalhos em português
```

### Estrutura do Repositório

```text
src/          Runtime em C99 com extensões GCC/Clang (plataforma, compat.h, kernels SIMD, modelo, tokenizers, ferramentas, engine e CLI)
gui/          Interface gráfica em C++17 com Dear ImGui (Win32 + Direct3D 11 / GLFW + OpenGL 3)
web/          Aplicação web em TypeScript sobre o build WebAssembly (WASI + SIMD128)
scripts/      Conversor de modelos Hugging Face (convert.ts), download, benchmark e avaliação (Bun)
tests/        Testes unitários em C e testes de integração / paridade numérica em TypeScript
docs/         Documentação detalhada de arquitetura, formato binário, modelos e decisões
```

---

## Arquitetura e Desempenho

| Métrica (i7-10610U, Qwen2.5-0.5B Q8, prompt de 88 tokens) | v0.1 | **Atual** |
|---|---:|---:|
| Tempo até o primeiro token (TTFT) | 29,0 s | **1,3 s** |
| Velocidade de leitura (Prefill) | 3,0 tok/s | **67–71 tok/s** |
| Velocidade de escrita (Decode) | 2,0 tok/s | **22–26 tok/s** |
| Consumo de heap (além dos pesos via `mmap`) | 1024 MiB | **22 MiB** |
| Perplexidade (texto PT-BR, 164 tokens) | 5,2750 | **5,2774 (+0,05%)** |

A tabela acima registra medições anteriores; ela não traz abertura a frio nem pico de RSS, e não registra todas as condições de cada número.

### Próximos critérios de entrega

Para a configuração de referência (Qwen2.5-0.5B Q8 no executável autocontido de `make qwen`), a próxima entrega precisa registrar estas métricas. A primeira medição está abaixo; a abertura a frio ainda falta, porque esvaziar o cache de páginas no macOS (`sudo purge`) pede administrador.

| Métrica | Definição | Fonte | Resultado (M1 Pro, ver abaixo) |
|---|---|---|---|
| Abertura a frio | do início do processo até o modelo pronto para o primeiro prompt, com o cache de páginas do sistema esvaziado antes (Linux: `drop_caches`; macOS: `purge`; Windows: reinício) | `load_seconds` das estatísticas, mais o tempo de parede | a medir (com o cache quente, `load_seconds` = 0,052 s) |
| TTFT | do início do processo ao primeiro token gerado; no chat inclui o prompt de sistema e exclui a espera pelo usuário | `ttft_seconds` | 0,205 s (49 tokens de prompt); 1,69 s (388 tokens) |
| Prefill | tokens de prompt por segundo | `prefill_tokens_per_second` | 318 tok/s (49 tokens); 237 tok/s (388 tokens) |
| Decode | tokens gerados por segundo | `decode_tokens_per_second` | 78,5 tok/s (128 gerados); 70,8 tok/s (32 gerados, após 388 de prompt) |
| Pico de RSS | memória residente máxima do processo, incluindo as páginas mapeadas dos pesos que foram tocadas | `rss_peak_bytes` | 551 MiB (prompt curto); 557 MiB (prompt longo) |

Medição de 2026-12-01, mediana de 7 repetições seguidas (cache de páginas quente):

- **Hardware:** Apple M1 Pro, 8 núcleos (6 de desempenho e 2 de eficiência), `backend` `neon-dotprod`, 16 GB de RAM, SSD interno, na tomada, macOS 27.2.1.
- **Configuração:** commit `6fab200` com as mudanças ainda não commitadas desta revisão, Apple clang 21.0.0 (`make qwen`, `-O3`), `.smoe` com SHA-256 `9f6de891…89055260`, `--threads 8` (padrão), `--batch 32` (padrão), `--context` padrão (2048), temperatura 0 (greedy), sem `--prefix-cache`. Prompt curto: o de fotossíntese de `scripts/bench.ts`, 49 tokens, `--tokens 128`. Prompt longo: os primeiros 1400 bytes de `tests/goldens/eval-pt.txt`, 388 tokens, `--tokens 32`. As 7 saídas de cada cenário foram idênticas.
- **Variação (mín–máx):** decode de 63 a 82 tok/s no prompt curto; prefill de 224 a 269 tok/s no longo.

Cada resultado vem com:

- **Hardware:** modelo da CPU, núcleos físicos e lógicos, extensões usadas (`backend` nas estatísticas: AVX2, NEON...), RAM, tipo de disco, energia (tomada ou bateria) e sistema operacional com versão.
- **Configuração:** commit e compilador do binário, SHA-256 do `.smoe`, `--threads`, `--batch`, `--context`, prompt (texto ou arquivo e número de tokens), `--tokens`, temperatura, estado do `--prefix-cache` (frio ou quente), número de repetições e a mediana. `bun scripts/bench.ts` já roda cenários fixos com mediana e grava o relatório; a abertura a frio pede o cache de páginas esvaziado antes de cada repetição.

1. **Pesos mapeados direto do disco (`mmap` / `MapViewOfFile`):** sem cópia em RAM e sem cache duplicado.
2. **Produto escalar inteiro exato (Q8/Q5):** ativações quantizadas em blocos de 32 valores e acumulação float em ordem fixa de 8 lanes — reproduzida bit a bit nos kernels escalar, `AVX2`, `NEON` e `SIMD128`.
3. **Prefill em lote e Threadpool estático:** processa múltiplos tokens por leitura de linha de peso e particiona o trabalho de forma determinística entre os núcleos físicos.
4. **Validação na carga:** shapes, escalas e extents do `.smoe` são conferidos na abertura. O alinhamento do offset de cada tensor não é exigido: as leituras aceitam endereço sem alinhamento. Cada saída de produto matriz-vetor ainda passa por `isfinite`, para recusar um checkpoint fora da faixa numérica.

---

## Documentação Complementar

- **[docs/CAMINHOS.md](docs/CAMINHOS.md)** — Guia completo comparando cada modo de execução (CLI, GUI, Web, pacotes únicos) por sistema operacional.
- **[docs/INVENTARIO.md](docs/INVENTARIO.md)** — `smolmoe-inventario`: inventário defensivo só leitura da máquina, no Linux e no Windows (portas, usuários, persistência, binários com hash e assinatura) e comparação entre inventários.
- **[docs/PLANO-DEFESA.md](docs/PLANO-DEFESA.md)** — Plano e revisão do uso defensivo.
- **[docs/INSTALL.md](docs/INSTALL.md)** — Download e verificação dos binários prontos do GitHub Releases.
- **[docs/DESKTOP.md](docs/DESKTOP.md)** — Uso, atalhos e detalhes técnicos da interface gráfica (Dear ImGui).
- **[docs/WEB.md](docs/WEB.md)** — Como compilar e servir a versão WebAssembly no navegador.
- **[docs/MODELS.md](docs/MODELS.md)** — Como baixar, verificar ou converter modelos (Qwen2.5, Gemma 3, Phi-4-mini, Q5) do Hugging Face.
- **[docs/FORMAT.md](docs/FORMAT.md)** — Especificação binária dos contêineres `SMOEQ8`/`SMOEQ5` (v1, v2, v3), tokenizers (`SMQBP1`, `SMSPB1`) e trailer `SMOEBDL1`.
- **[Arquitetura](docs/ARCHITECTURE.md), [baseline](docs/BASELINE.md) e [experimentos](docs/EXPERIMENTS.md)** — Auditoria do runtime, benchmark em uma CPU lógica e comandos para medir prefixos, memória e geração JSON.
- **[ASM-01](docs/ASM-01.md)** — Produtos escalares Q5 e Q8 experimentais para Linux x86-64, testes bit a bit e medições pareadas no WSL2.
- **[docs/DECISIONS.md](docs/DECISIONS.md)** — Histórico de engenharia, benchmarks A/B e experimentos descartados.
- **[docs/ROADMAP.md](docs/ROADMAP.md)** — Próximos passos de otimização, novos modelos e ferramentas.
- **[CONTRIBUTING.md](CONTRIBUTING.md)** — Como compilar, o estilo do C e o que os testes cobrem.
- **[SECURITY.md](SECURITY.md)** — Como reportar uma falha ao abrir um arquivo de modelo.

## Licença

Código-fonte sob licença [MIT](LICENSE). Os pesos convertidos mantêm as condições de uso do modelo original (Apache-2.0 para Qwen2.5; Gemma Terms of Use para Gemma 3; MIT para Phi-4-mini e TinyStories); consulte [docs/MODELS.md](docs/MODELS.md) e [THIRD_PARTY.md](THIRD_PARTY.md).
