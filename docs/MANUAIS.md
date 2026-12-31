# Manuais de RFCs, português e comandos

## Biblioteca de textos integrais

O [leitor da janela](BIBLIOTECA.md) abre os documentos completos, permite pesquisa nos textos e importa arquivos TXT e Markdown.
Use `make manuais-biblioteca` para gerar os volumes. O catálogo de verbetes rápidos continua independente.

## RFCs da Internet

O [guia de RFCs](RFCS.md) reúne 32 resumos em português, com exemplos e referências aos textos oficiais em inglês.
O catálogo local inclui um índice e funciona sem modelo. Use uma versão dos executáveis que reconheça a plataforma `rfc`.

```sh
make manuais-rfc
build/smolmoe --buscar-manual --manuais manuais/rfc.smman --prompt "Como funciona o HTTP/3?"
build/smolmoe-gui --manual --manuais manuais/rfc.smman
```

No Windows, após `make gui manuais-rfc`, abra `kit\RFCs.cmd`. Digite `índice`, `RFC 9000`, `RFC9000`, `9000` ou `QUIC`.
Os modos preciso e rápido usam o mesmo índice. A consulta retorna um resumo por vez. No catálogo completo,
prefira "Como usar ssh?" para exemplos do comando e "O que é SSH?" para a RFC. A janela também consulta
os verbetes do catálogo completo em modo Manual e mantém a consulta de comandos fixos de leitura.

Para guardar os textos integrais, execute `make manuais-rfc-textos` com acesso à internet. A primeira execução baixa
os arquivos do [RFC Editor](https://www.rfc-editor.org/), verifica o SHA-256 de cada um e mantém os avisos originais.
Para ler a RFC 9000 offline, abra `manuais/rfc/rfc9000.txt`. A busca usa o índice de termos dos resumos.
Para incluir outro documento, siga o formato de `docs/RFCS.md` com título, termos, parágrafo e link,
e registre o SHA-256 do original em `scripts/manuais/rfc-sha256.json`. Gere os dois catálogos novamente.

## Português do Brasil

O [guia](PORTUGUES-BR.md) é a fonte dos 58 verbetes. O Bun gera o catálogo sem baixar arquivos.
Na raiz do projeto, use o executável recém-compilado. Leitores antigos desconhecem a plataforma `pt-br`.

```sh
make manuais-pt-br
build/smolmoe --buscar-manual --manuais manuais/pt-br.smman --prompt "Como usar os porquês?"
build/smolmoe-gui --manual --manuais manuais/pt-br.smman
build/smolmoe --model qwen-1.5b --manuais manuais/pt-br.smman
```

As duas primeiras consultas mostram o verbete sem usar pesos. Na janela, use o catálogo separado para abrir o
modo de português. No Windows, `kit\Portugues.cmd` abre essa janela após `make gui manuais-pt-br`.
No chat com modelo, a busca acrescenta o verbete à pergunta e avisa qual foi usado. A resposta do modelo pode
variar. O catálogo completo também traz os verbetes, com prioridade sobre as sugestões de comandos.

Em ambos os modos de busca, a frase mais longa encontrada vence. A busca ignora maiúsculas, acentos e
pontuação. Para editar, crie um título de nível três no guia, seguido de um comentário como
`<!-- crase | acento grave | =à noite -->` e um parágrafo. A primeira expressão identifica o verbete.
O sinal `=` restringe a expressão à consulta inteira. Assim, “por quê?” pode abrir o verbete sem que
“por que o computador travou?” faça o mesmo. Gere novamente os catálogos depois de editar a fonte.

## Manuais de comandos (tldr-pages)

Os manuais dão ao modelo exemplos reais de linha de comando de 7143 páginas do tldr-pages (Linux, Windows e
multiplataforma; 7055 nomes diferentes, porque um nome pode ter página em mais de uma plataforma). Das 80 ferramentas
da lista local `scripts/manuais/kali.ts`, 65 têm página. Os manuais complementam o livro de comandos (`src/book.c`):
o livro cobre as tarefas de manutenção com exemplos em português, e os manuais cobrem os comandos que a pergunta
cita pelo nome. 6999 nomes podem ser achados assim. Os outros 56 só entram pela busca por tarefa: são palavras comuns
(`file`, `top`, `date`), nomes de uma letra (`x`, `q`) e sinais (`[`, `%`).

Os manuais estão **desligados por padrão** até o eval cego (abaixo) mostrar ganho.

## Como usar

```sh
make manuais                                                   # baixa o tldr-pages no commit fixo e gera manuais/tldr.smman
build/smolmoe --model qwen-1.5b --manuais manuais/tldr.smman   # chat com os manuais (pesos: make qwen-1.5b-weights)
```

O chat precisa de um modelo: `--model` aceita um apelido (`qwen`, `qwen-1.5b`, `granite`...), uma pasta ou um arquivo
`.smoe`. Só um executável com os pesos dentro (`make qwen`) dispensa a opção.

Também dá para ligar pela variável `SMOLMOE_MANUAIS=manuais/tldr.smman`. No chat, a linha `(manual: tar)` no
stderr diz qual manual foi junto da mensagem. Com `--chat --prompt`, os manuais valem sem `--book`.

### Modo preciso e modo rápido

`--modo-manuais preciso|rapido` escolhe a busca. Vale no chat do terminal, em `--chat --prompt`, em `--buscar-manual` e na
janela desktop. Não tem relação com `--fast`, que muda as contas do modelo.

| | `preciso` (padrão) | `rapido` |
|---|---|---|
| pelo nome, com nomes compostos e preferência de plataforma | sim; um nome só de passagem cede a uma intenção clara | sim, sem olhar a intenção |
| vários comandos citados | o que usa os outros nos exemplos | o primeiro citado |
| pela tarefa, sem citar um comando | intenção clara ou busca por palavras com filtro de tópico quando houver evidência | não |
| exemplos | até 3, os mais próximos da pergunta | 1, o mais próximo da pergunta; sem palavra em comum, o primeiro da página |

O `preciso` reconhece intenções claras, uma ação com o seu objeto ("listar arquivos ocultos", "ver a memória livre"), e
escolhe a página do sistema em questão. Quando as regras apontam para páginas diferentes, nenhuma intenção vale. Sem
intenção clara, sem comando citado e sem sinal de tarefa de computador, ele se abstém: não mostra trecho nenhum. As
regras cobrem tarefas comuns, não todas, e a busca por palavras ainda pode errar.

Quando a intenção não aponta para uma página direta, o `preciso` pode limitar a recuperação a arquivos e texto,
armazenamento, compactação, processos e sistema, controle de versão ou bancos. As famílias de páginas e os sinais de
cada tópico ficam em `src/tldr_topics.inc`. Um comando mencionado explicitamente e a plataforma solicitada continuam
a orientar a escolha. Se um tópico está claro e não há evidência dentro dele, a busca pode devolver ausência de trecho.

O `rapido` seleciona a página por nome e usa os radicais textuais para ordenar apenas os exemplos dela. O carregador
mantém a validação de formato, contagens, ordem e exemplos exibidos e dispensa o índice global de busca por tarefa.
O livro de comandos, quando ligado, também pode ser usado no chat.

O [manual de experimentação local](EXPERIMENTACAO-LOCAL.md) descreve como executar o benchmark e adaptar o catálogo.
A página `smolmoe-benchmark` leva os comandos do experimento para o catálogo ampliado. Os dados desta rodada estão
no [relatório de tópicos](RELATORIO-TOPICOS-MANUAIS.md).

```sh
build/smolmoe --buscar-manual --modo-manuais rapido --manuais manuais/tldr.smman --prompt "como usar o tar?"
```

### Consulta sem modelo

`--buscar-manual` mostra o trecho que o chat poria antes da pergunta e termina. Não abre pesos (nem os de um executável
que já os traz), não chama ferramentas e não executa os exemplos:

```sh
build/smolmoe --buscar-manual --manuais manuais/tldr.smman --prompt "como usar o tar?"
build/smolmoe --buscar-manual --manuais manuais/tldr.smman --prompt "como listar todos os arquivos ocultos?"
build/smolmoe --buscar-manual --manuais manuais/tldr.smman --shell pwsh --prompt "como usar o tasklist?"
SMOLMOE_MANUAIS=manuais/tldr.smman build/smolmoe --buscar-manual --prompt "como fazer um git commit?"
```

- **Entrada:** `--prompt` com a pergunta, e o arquivo em `--manuais` ou `SMOLMOE_MANUAIS`. `--shell` escolhe a plataforma
  preferida, como no chat (sem ela, a do shell que abriu o programa ou a do sistema); o shell não é iniciado nem precisa
  estar instalado. `--modo-manuais` escolhe a busca (acima). Qualquer outra opção é recusada, inclusive as de outro modo, as de modelo e as que gravam arquivos.
- **Busca:** a mesma do chat, sem o livro de comandos.
- **Saída:** só o trecho, com o nome da página e a fonte, no stdout. Erros e avisos vão para o stderr.

| código | significado |
|---|---|
| 0 | achou um trecho |
| 1 | uso errado, ou arquivo de manuais ausente ou inválido |
| 2 | nenhum trecho para a pergunta (stdout vazio) |

Os dados vêm do [tldr-pages](https://github.com/tldr-pages/tldr), sob CC BY 4.0 (veja `THIRD_PARTY.md`). O arquivo
gerado tem cerca de 4,5 MB e ocupa uns 6,4 MB de memória, contados à parte do orçamento do modelo. A latência
da consulta está no [relatório de carga](RELATORIO-CARGA-MANUAIS.md), e a de cada modo, no
[relatório de modos](RELATORIO-MODOS-MANUAIS.md).

**Confiança:** o arquivo é lido como dado confiável, do mesmo jeito que o modelo. O carregador recusa arquivos
malformados (contagens fora do intervalo, bytes de controle ou NUL, três crases seguidas, que fechariam o bloco do
prompt, páginas fora de ordem), mas um arquivo bem formado com exemplos maliciosos passaria. Gere o seu com
`make manuais`. Num clone, o gerador só lê os arquivos que o git versiona (um arquivo solto ou ignorado na pasta não
entra) e para se o git falhar; o cabeçalho traz o commit do tldr-pages, com `+modificado` quando um arquivo versionado
foi mudado, e `baixar.ts` se recusa a seguir nesse caso.

## Todos os manuais num arquivo só

```sh
make manuais-todos                            # baixa as fontes e gera manuais/todos.smman
build/smolmoe --model qwen-1.5b --manuais manuais/todos.smman
```

O `todos.smman` reúne 10.163 páginas de comandos com 43.168 exemplos, 58 verbetes de português, 32 resumos de RFCs e um índice.

| fonte | o que traz | páginas | licença |
|---|---|---|---|
| tldr-pages | os mesmos do `tldr.smman`, mais Android, macOS, BSDs, SunOS, DOS e Cisco IOS | 7627 | CC BY 4.0 |
| Microsoft Learn | comandos do Windows e cmdlets do PowerShell que o tldr não tem | 864 | CC BY 4.0 |
| Microsoft Learn | Transact-SQL, DBCC, `sys.dm_*` e procedures `sp_*` com exemplo (SQL Server) | 1454 | CC BY 4.0 |
| PostgreSQL | referência dos comandos SQL | 181 | licença PostgreSQL |
| cheat/cheatsheets | só o que nenhuma outra fonte tem (`nmcli`) | 14 | CC0 |
| `scripts/manuais/proprios/` | comandos de manutenção e consulta do benchmark local | 23 | a do projeto |
| `docs/RFCS.md` | resumos de RFCs e índice | 33 | a do projeto |
| `docs/PORTUGUES-BR.md` | português brasileiro, exemplos e exercícios | 58 | a do projeto |

- **Uma fonte não substitui a outra:** o tldr vem primeiro, depois as próprias, e as demais só preenchem o que falta.
- **Um comando por exemplo:** o que não cabe numa linha sem mudar de sentido (scripts, lotes com `GO` que dependem da
  ordem, texto com quebra de linha) fica de fora. Uma página sem exemplo mostra a sintaxe, quando é curta.
- **SQL, Android, macOS, BSD, DOS e Cisco só entram quando a mensagem cita o sistema** ("no postgres", "no SQL Server",
  "no android"). Sem isso, `update` ou `input` seriam palavras comuns, e não daria para saber de qual banco se fala.
  Com o sistema citado, a ordem é: nome entre as páginas dele, nome entre as outras (`pg_dump`), tarefa entre as dele.
- **As descrições da Microsoft e do Postgres estão em inglês.** As do SQL Server usam os bancos de exemplo da Microsoft
  (`AdventureWorks`): o modelo precisa trocar os nomes.
- **A Gentoo Wiki ficou de fora:** o `robots.txt` dela recusa agentes de IA e o download automático dá 403.
- **Não foi medido com modelo.** A busca foi conferida com cerca de 40 perguntas, algumas usadas para ajustá-la: isso não
  é um teste cego. O ganho nas respostas ainda precisa de um eval próprio.

## O que vai para o modelo

Antes da mensagem vai um bloco como este, com no máximo 3 exemplos da página:

````text
Exemplos do manual de tar (tldr-pages): Ferramenta de compressão de arquivos
```bash
# Extrai arquivos de um arquivo (compactado)
tar xvf <path/to/source.tar.ext>
...
```
````

As descrições estão em português quando o exemplo tem par na tradução: o par é o exemplo com o mesmo comando, com
as opções iguais (as do Linux, com `-`, e as do Windows, com `/`), as escolhas iguais, todas elas (`{{1|2|9}}`), os números iguais (`head -n {{10}}`) e só os valores a
preencher trocados (`{{package}}` e `{{pacote}}`). Nunca vale a posição na página, porque as traduções ficam para trás e
mudam a ordem. 473 páginas têm todos os exemplos em português; outras têm só os que acharam par.
Páginas que só apontam para outra (`netexec` é apelido de `nxc`) levam os exemplos da original. Nas outras, as
descrições ficam em inglês. Páginas do Windows vão num bloco `powershell`, as demais num bloco `bash`.

## Como a página é escolhida

No modo `preciso`, na ordem abaixo; a primeira regra que acha alguma coisa vale. O `rapido` usa só o nome e o livro.

1. **Pelo nome.** No `preciso`, um nome só de passagem ("extrair um arquivo zip") cede à página da intenção clara. Uma palavra da mensagem que é o nome de uma página: "como usar o **nmap**...". Duas palavras viram
   uma página composta ("git commit" é `git-commit`). Não contam como nome:
   - palavras com acento ("força" não é `for`);
   - opções ("-sV");
   - pedaços de um caminho (`/opt/lab`, `C:\Windows`);
   - palavras em maiúsculas quando a mensagem tem duas ou mais ("HTTP HEAD"); uma sozinha conta ("Rode o NMAP");
   - nomes que também são palavras comuns, do português ou do inglês técnico (`date`, `time`, `host`, `hash`, `para`;
     lista em `scripts/manuais/gen.ts`), e os que as próprias descrições em português do tldr usam como palavra
     comum: pelo menos 5 vezes e, por palavra escrita, mais de 4 vezes o que aparecem nas inglesas (`nova`, `ex`).

   Quando a mensagem cita mais de um comando, ganha o comando cujos exemplos usam o outro: em "força bruta no ssh com
   o hydra", os exemplos do `hydra` citam ssh, então vai o `hydra`. Num chat de Windows vale primeiro a página
   `windows/` de um nome, nos outros a `linux/`, e depois a comum. Um nome que só tem página da outra plataforma
   ainda vale, com o bloco da shell dela: quem pergunta pelo `ipconfig` num Linux quer saber do comando do Windows.
   O nome vem antes do livro: uma mensagem que cita um comando leva a página dele mesmo quando também casa uma tarefa
   do livro.
2. **O livro de comandos**, quando está ligado e a mensagem casa uma tarefa dele.
3. **Pela tarefa.** Primeiro a página da intenção clara. Sem ela, e só quando a mensagem trata de uma tarefa de
   computador, a busca por palavras, que não responde a uma pergunta de leitura com uma página que remove. Nos outros
   casos, nenhum trecho. Na busca por palavras, as palavras da mensagem, reduzidas ao radical pelo mesmo stemmer do livro, contra as descrições
   de cada exemplo. Um glossário de uns 200 termos leva o português ao inglês das descrições (senha → password,
   escanear → scan). Cada radical pesa pela raridade (idf). O exemplo precisa de pelo menos 12000 pontos, vindos de
   pelo menos 2 palavras diferentes da mensagem. Os limiares foram escolhidos testando perguntas do dia a dia e de
   manutenção: com 8000, entravam páginas sem relação (`bpftool` para "dispositivos na minha rede").

Dentro da página vão os exemplos que mais casam com a mensagem, completados pelos primeiros da página até 3, na
ordem da página.

**Segurança:** os manuais só põem exemplos no prompt e não mudam o que acontece com a resposta. No chat interativo,
ela passa pela conferência de comandos e pelo classificador de risco como antes, nas mesmas condições (terminal,
opções, blocos de código). Com `--chat --prompt` não há conferência nem aviso, com ou sem manuais: a resposta só é
impressa.

## O eval cego

`scripts/manuais/eval.ts` compara, nas mesmas perguntas, quatro braços:

| braço | o que vai no prompt |
|---|---|
| A | só a pergunta |
| M | a pergunta com `--manuais` |
| L | a pergunta com o livro (`--book`) |
| LM | os dois |

A regra para ligar os manuais por padrão, as duas condições juntas: M contra A, ou LM contra L, conserta mais do que
quebra com p < 0,05 no teste do sinal pareado unilateral, e a mediana do tempo por resposta fica em no máximo o dobro
da do outro braço. O resumo dá uma decisão só, com esses dois contrastes. LM contra A aparece só como informação: ele
contaria o ganho do livro como se fosse dos manuais.

Só conta a resposta final, depois do último `</think>`; um pensamento que não fechou (resposta cortada pelo limite de
tokens) conta como resposta vazia. Um mesmo comando de um bloco de código (uma linha, com as continuações `\` do sh ou
a crase do PowerShell) precisa casar todos os padrões obrigatórios. Os padrões não distinguem maiúsculas: `-L` e
`-l` são iguais para eles.

Os braços de uma pergunta rodam em seguida, numa das ordens que equilibram cada par (cada rotação e a inversa dela). As
perguntas recebem as ordens embaralhadas pelo hash do id, não pela posição no conjunto, e cada resposta guarda a posição
em que rodou. O tempo é o relógio de cada execução inteira. Cada resposta guarda o hash do conjunto (que inclui a
rubrica), do binário, dos manuais, do modelo, da config e do tokenizador. O `gerar` não continua um arquivo de outra
origem. O `resumo` recusa um braço que não tenha exatamente as perguntas do conjunto lido agora, uma vez cada, todas
daquele braço e da mesma origem. Ele lista as perguntas consertadas e quebradas e repete cada comparação sem as cinco
perguntas expostas na revisão (abaixo), só como análise de sensibilidade: a decisão usa o conjunto inteiro.

O conjunto (`tests/evals/manuais/perguntas.json`, 120 perguntas, no formato do `tests/evals/livro-2`) foi escrito
pelo painel adversário sem ler os manuais, a busca nem este documento. Cinco itens (man-028, 040, 085, 092 e 117)
apareceram nos achados da revisão; as correções que eles motivaram são regras gerais, nunca ajustes para eles
(`docs/DECISIONS.md`, iteração 15).

```sh
bun scripts/manuais/eval.ts gerar --bracos A,M,L,LM --modelo models/dolphin3.0-llama3.2-1b
bun scripts/manuais/eval.ts resumo --modelo models/dolphin3.0-llama3.2-1b
```

A bateria também tem dois casos de manual (`manual-nmap` e `manual-tar`). Eles só rodam com
`bun scripts/bateria.ts --manuais manuais/tldr.smman`.

## Cobertura do Kali

`make manuais` informa quantas ferramentas da lista local em `scripts/manuais/kali.ts` (80 escolhidas à mão, não a lista
oficial do Kali) têm página. No commit fixo são 65
de 80. Faltam: wireshark, ettercap, bettercap, responder, crackmapexec, dnsenum, fierce, sslyze, testssl.sh,
zaproxy, ncrack, hash-identifier, volatility, ghidra e reaver. Algumas têm substitutos com página (`tshark` para o
wireshark, `netexec` para o crackmapexec).

## Arquivos

| arquivo | papel |
|---|---|
| `scripts/manuais/tldr.ts` | lê uma página do tldr e junta a tradução pt_BR |
| `scripts/manuais/glossario.ts` | glossário português → inglês e stopwords inglesas |
| `scripts/manuais/gen.ts` | gera o `.smman` (formato descrito no topo do arquivo) |
| `scripts/manuais/baixar.ts` | clona o tldr no commit fixo (`TLDR_COMMIT` no Makefile) |
| `scripts/manuais/eval.ts` | o eval cego |
| `scripts/manuais/todos.ts` | gera o `todos.smman` (formato SMMAN2: cada página diz a fonte) |
| `scripts/manuais/extrair.ts` | lê o Markdown da Microsoft, o SGML do PostgreSQL e o cheat |
| `scripts/manuais/fontes.ts` | repositórios e commits fixos, com download só das pastas usadas |
| `scripts/manuais/glossario-sql.ts` | glossário extra do `todos.smman` |
| `scripts/manuais/proprios/` | páginas escritas aqui |
| `src/tldr.c`, `src/tldr.h` | carga e busca no runtime; `context_prefix` decide entre manual e livro |
| `src/main.c` | `--manuais` e a consulta sem modelo, `--buscar-manual` |
| `tests/test_tldr.c`, `tests/manuais.test.ts`, `tests/buscar-manual.test.ts` | testes, sobre um mini-tldr em `tests/fixtures/manuais` |

A janela desktop usa os manuais com `--manuais ARQUIVO` (ou `SMOLMOE_MANUAIS`), sem o livro de comandos e com as ferramentas desligadas: com as duas coisas ligadas, o Qwen2.5 1.5B respondeu com uma chamada de ferramenta para o `nmap` em vez do comando. A página web ainda não usa os manuais.
