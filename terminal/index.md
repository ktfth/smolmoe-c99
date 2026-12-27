# Linha de comando

Use o chat no terminal, envie prompts em scripts, configure as ferramentas locais e entenda os limites da execução de comandos.

## Chat interativo no terminal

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

## Resposta única para scripts e pipes

Use `--chat --prompt "..."` para responder uma vez no `stdout` (estatísticas saem em JSON no `stderr`):

```sh
./dist/qwen-pt --chat --prompt "Quanto é 7 mais 5? Responda apenas com o número."
```

Saída:

```text
12
{"version":"0.6.0","backend":"avx2","threads":4,"batch":32,...,"ttft_seconds":0.858,"prefill_tokens_per_second":79.7,...}
```

## Ferramentas nativas no chat (`data_atual`, `dias_ate`, `calcular`, `converter`, `contar`)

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

## Execução de comandos no shell (`!comando`)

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

## Ler um log (`/ler`)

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

## Conferência dos comandos das respostas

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

## Livro de comandos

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

> As consultas ao catálogo de português exigem a [compilação da versão em desenvolvimento](https://smolmoe-c99.aldeia-viva.com.br/compilacao/).

## Português do Brasil

O [guia de português brasileiro](https://smolmoe-c99.aldeia-viva.com.br/portugues/) reúne 58 verbetes com exemplos e exercícios.
Para consultar sem modelo, compile o programa e gere o guia localmente com Bun.

```sh
make manuais-pt-br
build/smolmoe --buscar-manual --manuais manuais/pt-br.smman --prompt "Mal ou mau?"
build/smolmoe-gui --manual --manuais manuais/pt-br.smman
```

No Windows, depois de `make gui manuais-pt-br`, abra `kit\Portugues.cmd`. O chat também aceita o guia por
`--manuais`. Para combinar português e comandos, veja [como gerar o catálogo completo](https://smolmoe-c99.aldeia-viva.com.br/manuais/).

## Manuais de comandos (experimental)

`make manuais` gera `manuais/tldr.smman` a partir do [tldr-pages](https://github.com/tldr-pages/tldr) (CC BY 4.0): exemplos reais de 7143 páginas de comandos, inclusive 65 das 80 ferramentas de segurança de uma lista local. Com `--manuais manuais/tldr.smman` (ou `SMOLMOE_MANUAIS`), uma pergunta que cita um comando leva até 3 exemplos dele ao modelo, e o chat avisa `(manual: nmap)`. Fica desligado por padrão até o teste cego mostrar ganho. `make manuais-todos` gera `manuais/todos.smman`, que soma Windows, PowerShell, SQL Server, PostgreSQL, Android e macOS. Detalhes em `docs/MANUAIS.md`.

---

## Modo Manual (sem modelo)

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
  - Na janela, o botão **Modo Manual (sem modelo)** na primeira tela, ou `smolmoe-gui --manual` (veja [docs/DESKTOP.md](https://smolmoe-c99.aldeia-viva.com.br/desktop/)).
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

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/terminal/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/README.md)
