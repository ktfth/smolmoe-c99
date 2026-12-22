# Decisões: o que caiu e o que sustenta o projeto

Este documento registra a revisão da v0.1 para a v0.2, feita com um critério simples: cada ideia precisa provar,
com medição, que serve ao objetivo **"modelo com alta eficiência, em produção"**. O que não provou foi removido.

Ambiente de medição: Intel i7-10610U (4 núcleos / 8 threads), 32 GB de RAM, Windows 11 e WSL2 (Linux 6.18), GCC 15.1
(MinGW UCRT64) e GCC 13 (Linux), modelo Qwen2.5-0.5B-Instruct Q8 (531 MiB).

## Ideias derrubadas

### 1. Cache LRU próprio de "tiles" sobre `pread`, para "memória limitada"

**Tese original:** ler os pesos sob demanda em blocos de 64 KB, com um cache associativo de 4 vias dentro de um
orçamento de memória.

**Por que caiu:**

- **Os pesos ficavam duas vezes na RAM:** uma no page cache do kernel (que o `pread` preenche) e outra no cache da
  aplicação. O "orçamento" excluía justamente a cópia maior, então a promessa de memória limitada não se cumpria.
- Havia lookup com hash e LRU **para cada pedaço de linha**, e uma chamada `tile_get` **para cada elemento** de norma e
  de viés.
- Com o modelo inteiro cabendo no cache (orçamento de 1 GiB), o decode continuava em 2 tok/s. Portanto o gargalo nunca
  foi o disco.

**Substituto:** `mmap` / `MapViewOfFile`. Leitura sem cópia, uma única cópia na RAM, páginas limpas que o SO pode
descartar sob pressão, e readahead do kernel. O `--memory-mib` passou a ter um significado honesto: o teto do heap (KV,
ativações, tokenizer). Heap medido: 22 MiB em vez de 1024 MiB.

### 2. "AVX2" que soma na ordem escalar

**Tese original:** garantir resultado idêntico entre escalar e AVX2 somando os produtos um a um, na ordem das colunas.

**Por que caiu:** o AVX2 só convertia e multiplicava; a soma continuava sequencial. Era SIMD apenas no nome. Para
manter a identidade bit a bit, o código abria mão de quase todo o ganho do SIMD.

**Substituto:** quantizar as ativações em Q8 (bloco de 32) e fazer o **produto inteiro exato** (`maddubs`/`madd`). A
soma inteira não depende de ordem; a acumulação em float segue uma ordem fixa de 8 lanes, que o escalar reproduz. A
identidade bit a bit continua garantida, agora sem custo de desempenho.

**Custo medido em qualidade:** perplexidade 5,2750 → 5,2774 (**+0,046%**), top-1 idêntico em 96,3% das posições e KL
médio de 0,0015 nats, em 164 tokens de texto em português com teacher forcing contra o motor da v0.1
(`scripts/compare-traces.ts`).

### 3. Uma única thread

Decode é limitado por banda de memória; uma thread não satura o barramento. Agora há um pool com partição estática
de linhas, e o resultado é idêntico com 1 a 256 threads (testado).

### 4. Prefill sequencial, um token por vez

Cada token do prompt relia todos os pesos. Agora o mesmo caminho de código processa lotes (padrão de 32 tokens), e o
kernel `x4` lê cada linha de pesos uma vez para 4 tokens, com 4 acumuladores independentes que escondem a latência de
soma em ponto flutuante. Prefill numa thread: 22 → 43 tok/s; com 4 threads: 67–95 tok/s.

### 5. Recalcular `powf`/`cosf`/`sinf` do RoPE por cabeça, por camada

Eram 24 camadas × 16 cabeças × 32 pares × 3 funções transcendentais por token. Agora a tabela é calculada uma vez
por token (em double) e reaproveitada em todas as camadas e cabeças.

### 6. Validar escalas Q8 a cada acesso

Um `isfinite` por bloco no laço mais quente. Agora todas as escalas e todos os valores F32 são validados **uma vez, na
carga, em paralelo**. A segurança é a mesma (checkpoints corrompidos continuam sendo recusados, e há testes para
isso), sem custo no laço.

### 7. Limite do prompt em bytes igual ao contexto em tokens

Um texto em português de 600 bytes (cerca de 160 tokens) era recusado com contexto de 512 tokens. O limite agora é de
4 bytes por posição de contexto, e a checagem real é feita sobre os tokens.

### 8. Só Linux/POSIX

O código original nem compilava no Windows. Agora existe uma camada de plataforma (`src/platform.c`,
`src/threadpool.c`) para Win32 e POSIX, com argv em UTF-8 no Windows, stdout binário e saída que nunca corta um
caractere UTF-8 no meio (importante em streaming no console).

### 9. Narrativa "inspirado no Kimi K3" e "MoE"

Nenhum modelo MoE treinado roda nesta base; os dois modelos reais são densos. A documentação deixou de vender MoE e
diz exatamente o que existe. O código de roteamento continua, porque é pequeno e coberto por testes sintéticos, mas
**suportar um MoE treinado de verdade** passou a ser item explícito do roadmap. Sem isso, o nome do projeto é uma
promessa e não uma capacidade.

### 10. Higiene do repositório

- Binário Linux pré-compilado sem procedência reproduzível: removido (o CI compila).
- 531 MiB de pesos dentro da árvore de código: movidos para `models/` e ignorados pelo git.
- Logs e JSONs de validação da versão antiga: removidos da árvore (continuam no primeiro commit). Eles descreviam um
  motor que não existe mais.
- Um arquivo C de 800 linhas com vários comandos por linha virou módulos coesos de 100 a 450 linhas.
- Testes em Python (que dependiam de recursos removidos) deram lugar a testes C (kernels, pool) e a uma suíte
  TypeScript/Bun (integração, validação de entradas hostis, goldens do tokenizer, modelos reais).


## Iteração 2: quantização abaixo de 8 bits

Ferramentas novas para decidir com dados: `--perplexity` (NLL com teacher forcing no próprio runtime) e
`smolmoe-quantize --simulate-bits N` (restringe os pesos Q8 a uma grade de N bits sem escrever kernels). Avaliação:
`tests/goldens/eval-pt.txt`, 1038 tokens de português em vários registros (narrativa, notícia, receita, ciência,
diálogo, código). **Limitação:** o texto foi escrito para o teste e é uma amostra única; diferenças abaixo de ~1% estão
dentro do ruído.

### Correção de uma afirmação minha

Na iteração 1 eu escrevi que o decode estava "no teto de banda de memória". Isso só vale para o Q8 com 4 threads neste
notebook (~15 GB/s). Um formato menor desloca o gargalo para a computação, porque o i7-10610U (15 W) baixa o clock com
AVX2 em todos os núcleos. A frase "basta ler menos bytes" estava errada da forma como a escrevi.

### Q4 (bloco 32, escala f16): derrubado

| Variante | Bytes/token | Perplexidade | Δ vs Q8 |
|---|---|---|---|
| Q8 | 556 MB | 11,39 | — |
| Q4 só no FFN | 380 MB | 12,86 | +12,9% |
| Q4 exceto embedding | 355 MB | 13,36 | +17,3% |
| Q4 em tudo | 278 MB | 13,76 | +20,8% |

O critério de aceite era menos de 3%. Num modelo de 0,5B, 4 bits destrói qualidade; a simulação de 4 bits (13,80)
reproduz o Q4 real, o que valida o método de simulação. Os kernels Q4 foram removidos. Um Q4 melhor (escalas por
sub-bloco, estilo K-quant) só volta a ser considerado com modelos de 1,5B ou mais.

### Q5 (bloco 32, escala f16, 22 bytes): mantido como opção de memória, não de velocidade

| | Q8 | Q5 | Q5 com embedding Q8 |
|---|---|---|---|
| Bytes por token | 556 MB | 340 MB (−39%) | 399 MB |
| Perplexidade | 11,39 | 11,58 (+1,7%) | 11,51 (+1,1%) |
| Decode, 1 thread | 15,5 tok/s | 11,9 tok/s | — |
| Decode, 4 threads | 27,3 tok/s | 17–22 tok/s | 19,2 tok/s |
| Decode, 8 threads | 25,5 tok/s | 25,4 tok/s | — |

Microbenchmark do kernel com dados no L1: Q8 1,7–2,2 ns por bloco, Q5 4,6 ns por bloco. O Q5 gasta cerca de 26
micro-ops por bloco (desempacotar 5 bits) contra cerca de 12 do Q8, num núcleo que despacha 4 por ciclo. Duas
otimizações foram medidas:

- Conversão f16 por F16C (instrução exata): decode de 15,7 para 22,1 tok/s. **Ficou.**
- Desempacotamento sem pressão na porta 5 e escalas pré-multiplicadas: nenhum ganho mensurável. Ficou por ser
  equivalente e mais simples de ler.

**Veredito:** neste hardware o Q5 não acelera; ele economiza 39% de RAM e disco por +1,7% de perplexidade. É útil em
máquinas apertadas e decisivo para modelos maiores (um Qwen 1,5B cai de 1,7 GB para 1,05 GB). O padrão continua sendo
Q8. Em máquinas com mais computação por byte de banda (desktops, servidores), o Q5 deve ganhar velocidade, mas isso
**não foi medido**.


## Iteração 3: o modelo é um arquivo, e o arquivo é um programa

### Ideia derrubada: "modelo = três arquivos + flags, sem conversa"

Para usar o Qwen era preciso apontar `--model`, `--config` e `--tokenizer`, montar um `--prompt` e rodar um processo por
pergunta. Qualquer pessoa fora do terminal desistiria antes da primeira resposta.

### O que entrou

| Medida (i7-10610U, Windows) | Três arquivos | `qwen-pt.exe` |
|---|---|---|
| Arquivos necessários | 3 + executável | 1 |
| Tamanho | 556 MB + 4 MB + 200 KB | 560 MB (340 MB com Q5) |
| Partida (`load_seconds`) | 0,19 s | 0,15 s |
| Hash dos logits | referência | idêntico (Windows e Linux, testado) |
| Dependências | — | só DLLs do sistema (KERNEL32, UCRT, SHELL32) |

- **Contêiner v3 com blobs** (`__config__`, `__tokenizer__`). O tokenizer e a config passaram a ser lidos de memória,
  num leitor único que serve tanto arquivo quanto blob.
- **`smolmoe-bundle`**: valida a consistência entre config, tokenizer e pesos construindo o modelo antes de escrever,
  e revalida a saída depois. Ele recusa, por exemplo, uma config com o número de camadas errado.
- **Chat multi-turno** com cache KV reaproveitado. A memória entre turnos foi testada ("Meu nome é Ana", depois "Qual é o
  meu nome?" responde "Ana") e o `/limpar` também ("Ana" some).

### Achados durante a iteração

- **Bug real no Windows em português:** as mensagens de erro do sistema saíam como "n�o", porque `FormatMessageA` usa
  a codepage local. Corrigido para `FormatMessageW` com conversão para UTF-8.
- **Qualidade do modelo, não do runtime:** perguntado sobre a capital do Brasil, o Qwen 0,5B respondeu "São Paulo".
  Um executável fácil de usar torna esses erros mais visíveis, e o README diz para revisar as respostas.
- **Revisão independente do código da iteração:** nada de segurança de memória, overflow ou posição de contexto. Os
  5 achados menores foram corrigidos:
  - Linha longa no console do Windows derrubava o chat; agora é cortada na fronteira de caractere e avisada.
  - Linhas longas viravam vários turnos.
  - Pares surrogate (emojis) partidos entre leituras viravam lixo.
  - Falha ao mapear o próprio executável era fatal.
  - `remove` + `rename` não era atômico no Windows (agora `MoveFileExW`).

  Um teste de regressão novo falha no binário antigo e passa no novo. A leitura via `ReadConsoleW` (console
  interativo do Windows) não é coberta por teste automático, porque um pipe não exercita esse caminho.

## Iteração 4: o modelo chama funções

A pergunta que motivou a iteração: "quanto tempo falta para o Natal?". O modelo não tem relógio e inventava ("10 dias
antes do Natal"). Com a data no prompt de sistema, errava a conta ("2026 − 2026 = 0 dias"). Um modelo de 0,5B não faz
aritmética de datas.

### Ideia derrubada: "o Qwen 0,5B não sabe chamar funções"

Ele sabe. Quem impedia era o runtime, de duas formas:

- O conversor marca todo token extra do Qwen como de controle, inclusive `<tool_call>`, e o sampler banía todos.
- O texto `<tool_call>` no prompt de sistema virava caracteres comuns, e no treino ele é um token só.

Corrigida a codificação, a probabilidade do primeiro token da resposta ser `<tool_call>` subiu da **posição 3183 para
a posição 1**, com p = 0,93 (pergunta em inglês) e 0,73 (em português). O texto do usuário continua codificado como
texto puro, então quem digita `<tool_call>` não injeta uma chamada (há teste para isso).

### Ideia derrubada: "basta o modelo extrair os argumentos"

A primeira versão de `dias_ate` recebia mês e dia como inteiros. O modelo escolhia a ferramenta certa, mas convertia
mal: "Natal" virava 30/11, e "12 de outubro" virava o mês 12. Converter nome de mês em número é raciocínio, e um 0,5B não
faz isso.

O que entrou foi o princípio de que **o modelo decide e copia, e o C calcula**:

- `dias_ate` recebe a data como texto, do jeito que o usuário escreveu. O `calendar.c` entende "25 de dezembro",
  "25/12", "2026-12-25" e feriados, inclusive os móveis (Páscoa, Carnaval, Corpus Christi, Dia das Mães e dos Pais).
- **Aterramento:** se a mensagem do usuário tem uma data, ela vale mais que o argumento do modelo. Um ano passado
  inventado pelo modelo é descartado, e vale a próxima ocorrência.
- **Portão por mensagem:** as ferramentas ficam declaradas no prompt de sistema, mas o sampler só pode produzir
  `<tool_call>` quando a mensagem fala de data ou de tempo ("hoje", "horas", "falta", uma data ou um feriado). Antes do
  portão, o modelo chamava `dias_ate` para "qual é a capital da França?".
- O resultado traz uma frase pronta (`resumo`) como **primeiro** campo. O modelo a copia, e para de escrever
  "49 dias atrás".

### Medição (`bun scripts/eval-tools.ts`)

Cada pergunta roda num chat novo, com o relógio fixo em 2026-11-06 10:30 (uma sexta-feira) e decodificação gulosa,
portanto o resultado é determinístico. Uma resposta só conta como certa com o número exato e sem "atrás"/"passou"
para datas futuras.

**Conjunto de desenvolvimento** (`--set dev`): 12 perguntas sobre datas e 5 de controle. Foi com ele que escolhi o
desenho. Por isso o número dele é otimista:

| Variante | Ferramenta certa | Resposta certa | As duas |
|---|---|---|---|
| A. `dias_ate(mes, dia)` inteiros, sem portão | 15/16 | 10/14 | 12/16 |
| B. data como texto, `calendar.c`, campo `resumo` | 13/16 | 13/14 | 13/16 |
| C. B sem os exemplos na descrição da ferramenta | 14/17 | 12/15 | 12/17 |
| D. B com portão por mensagem e aterramento | 17/17 | 13/15 | 15/17 |
| E. D com o `resumo` como primeiro campo | 17/17 | 14/15 | 16/17 |
| F. E com "Hoje é ..." no início do `resumo` (derrubada) | — | — | sessão: 4/17, era 10/17 |
| **G. E com validação da chamada e resposta nunca vazia (atual)** | **17/17** | **14/15** | **16/17** |

As variantes A e B ainda aceitavam "49 dias atrás" como certo, e a pergunta de carnaval só entrou na C. Por isso os
números de A e B estão otimistas.

**Perguntas novas.** Um revisor apontou o problema certo: medir no mesmo conjunto usado para escolher o desenho é
estudar com a prova. Fiz então dois conjuntos de perguntas novas, cada um escrito antes de rodar:

| Conjunto | Versão | Ferramenta certa | Resposta certa | As duas |
|---|---|---|---|---|
| `holdout`: 17 perguntas, inclusive controles com "hora", "horas" e "feriado" | E | 13/17 | 13/15 | 12/17 |
| `holdout`, depois de corrigir o que ele mostrou (já não é inédito) | G | 16/17 | 13/15 | 15/17 |
| **`holdout2`: 15 perguntas, rodado uma única vez** | **G** | **14/15** | **9/12** | **12/15** |

**O número honesto é o do `holdout2`: 12 de 15 (80%).** As perguntas sobre datas acertam bem mais que as outras: o
número de dias sai exato sempre que a ferramenta é chamada. O que o `holdout` revelou e foi corrigido:

- **Chamadas indevidas.** O portão abre com "horas" ou "feriado", e o modelo chamava `dias_ate` em "Quantas horas tem
  um dia?" ("Um dia tem 24 horas. Para 1 de janeiro de 2027 ... há 56 dias").
  - Correção: o runtime **valida a chamada antes de executar**. `dias_ate` só vale se a mensagem nomeia uma data ou um
    feriado.
  - Se nenhuma chamada da resposta vale, ela é desfeita (o cache KV é sobrescrito a partir do início da resposta), e o
    modelo responde de novo com as ferramentas banidas.
- **Respostas vazias.** Com o `<tool_call>` banido, a segunda escolha do modelo costumava ser o fim do texto. Agora o
  primeiro token de uma resposta nunca pode ser `<|im_end|>`.
- **Encadeamento de chamadas.** Agora há uma rodada de ferramenta por mensagem: depois do resultado, o modelo responde
  sem poder chamar de novo.

O que o `holdout2` mostrou, e fica **sem corrigir** de propósito (corrigir agora exigiria um terceiro conjunto inédito
para medir):

- "Falta muito para o réveillon?" sai com o número certo, mas como "55 dias atrás".
- "Estamos em que ano?" não abre o portão, porque "ano" não está na lista de palavras.
- Em "Quantos dias tem uma semana?", a chamada foi descartada. Na segunda tentativa, sem ferramentas, o modelo
  escreveu o JSON da chamada como texto, e ele aparece para o usuário.
- Dia da semana ("Quantos dias até sexta?") não é suportado por `dias_ate`.
- Perguntas de conhecimento falham com e sem ferramentas: "Dom Casmurro" sai como "José Saramago", e o maior planeta
  sai como "Mercúrio". O modelo tem 0,5B.

**Conversa longa** (`--session`): todas as perguntas numa conversa só. A resposta da pergunta *i* é o trecho de saída
que aparece quando a conversa passa de *i−1* para *i* perguntas. O script confere essa propriedade de prefixo, então ela
também testa o determinismo.

- Nas versões E e G, a escolha de ferramenta foi 11/17 e a resposta, 10/15. A validação não muda a conversa longa.
- No meio da conversa, o modelo deixa de chamar `data_atual` e inventa a hora ("14h") e o mês ("outubro").
- Esse continua sendo o ponto mais fraco. `/limpar` volta ao comportamento de chat novo.

### Custo

As declarações levam o prompt de sistema de 31 para 279 tokens. **Abrir o chat passou de 0,6 s para 5,9 s** neste
notebook (mediana de 3). Elas ficam ligadas por padrão no chat, e `--no-tools` desliga. Num contexto pequeno demais
(as declarações passariam de metade dele), o chat as desliga sozinho e avisa. O próximo passo para esconder esse custo
está no roadmap.

### Escopo honesto

- Só há ferramentas embutidas (`data_atual` e `dias_ate`), e só no chat interativo.
- Ferramentas definidas pelo usuário e o modo `--chat --prompt` com ferramentas ficam para o servidor compatível com
  OpenAI, que tem o campo `tools` e o contrato certo para isso.

## Iteração 5: esteira de desempenho e o trabalho fora das matrizes

Desempenho virou a prioridade. Antes de otimizar, o projeto ganhou como medir.

### A esteira

- `--profile`: o tempo de cada passada dividido por fase (normalização, QKV, atenção, FFN, ativação etc.), nas
  estatísticas JSON. Não muda nenhum bit do resultado (testado).
- `scripts/bench.ts`: cenários fixos ("leitura", com 301 tokens de entrada, e "chat", com 88 de entrada e 64 gerados),
  medianas, tempo por fase e comparação com uma base. Sai com erro se uma métrica piorar além do limiar.
- **Duas armadilhas de medição encontradas e corrigidas:**
  - O `--hash-logits` calcula as 151 mil pontuações do vocabulário para todo token do prompt (18,6% do tempo). O chat
    nunca faz isso, então ele saiu do benchmark. A igualdade entre rodadas é conferida pelo texto gerado.
  - O calor do notebook mudou a escrita de 21,5 para 15,5 tok/s com o mesmo código. Comparar com uma base medida em
    outro momento não é confiável aqui. O modo `--ab BINARIO_ANTIGO` roda os dois binários alternados na mesma sessão.

### O diagnóstico

Prefill de 388 tokens, 4 threads, antes da mudança:

| Fase | 1 thread | 4 threads |
|---|---|---|
| FFN (gate/up/down) | 66,7% | 56,1% |
| Atenção | 14,2% | 13,5% |
| Quantização + ativação + normalização | 9,2% | **21,3%** |
| QKV + saída da atenção | 9,7% | 8,8% |

A quantização, a ativação (SiLU com `expf`) e a normalização rodavam numa thread só e **não encolheram com 4 threads**.
Com 1, 2, 4 e 8 threads, o prefill ia a 30,8, 47,3, 54,8 e 62,4 tok/s.

### A mudança

- **Exponencial própria**, idêntica bit a bit no caminho escalar e no AVX2. Usa uma tabela de 32 valores de 2^(j/32)
  (gerada com aritmética inteira exata em `scripts/gen-exp-table.ts`) e um polinômio de grau 4, tudo em double, com um
  único arredondamento para float.
- **SiLU e quantização em AVX2**, idênticas bit a bit às versões escalares, inclusive em infinitos, NaN e todos os
  tamanhos de cauda.
- **Trabalho por token dividido entre as threads**, com a linha de cada token inteira numa thread só. Por isso o
  resultado não depende do número de threads.

### Ideias derrubadas

- **Exponencial em float (polinômio do Cephes):** errava 1 ulp em 10% das entradas, contra 0,01% do `expf` do sistema.
  Isso já bastou para mudar uma resposta do modelo (abaixo). A versão em double acerta o arredondamento em mais de
  99,99% e ficou.
- **"A mudança de exponencial é a única mudança numérica":** isso era uma hipótese até ser testada. O código novo
  compilado com o `expf` do sistema dá logits **idênticos bit a bit** aos do binário antigo em todas as 63 posições do
  teste. Vetorizar e paralelizar a quantização, a ativação e a normalização não mudou nenhum bit.

### Um efeito que a medição revelou

O teste de histórico do chat passou a falhar: "Meu nome é Ana e eu moro em Recife." virou "Meu nome é Renato…" na
resposta do modelo. O rastreamento dos logits mostrou o mecanismo:

- As posições 0 a 33 continuaram idênticas bit a bit.
- Nas posições 34 a 38 houve diferenças de 10⁻⁵ (uma exponencial 1 ulp diferente).
- Na posição 39, a diferença saltou para 0,39. Um valor que caía na fronteira de arredondamento de 8 bits mudou de
  degrau, e isso se propagou pelas 24 camadas.
- Na posição 55, a versão antiga escolhia entre dois tokens com margem de **0,02**, e a escolha virou.

O teste verifica o histórico do runtime, não a sorte do modelo. A mensagem passou a ser "Meu nome é Ana.", que as duas
versões respondem igual e com folga. **Lição:** um modelo que quantiza as ativações amplifica diferenças mínimas, e a
saída gulosa em empates próximos não é estável sob nenhuma mudança numérica.

### Resultado

| | Antes | Depois | Variação |
|---|---|---|---|
| Leitura (301 tokens), tok/s | 45,1 / 44,4 | 57,6 / 53,9 | **+27,6% / +21,5%** |
| Leitura do chat (88 tokens), tok/s | 47,9 / 51,0 | 66,7 / 67,5 | **+39,3% / +32,2%** |
| Tempo até o 1º token no chat | 2,08 / 1,96 s | 1,54 / 1,51 s | **−26% / −23%** |
| Escrita, tok/s | 19,1 / 16,8 | 21,4 / 16,5 | +11,7% / −2,1% (não confirmado) |
| Perplexidade (1038 tokens) | 11,3885 | 11,3681 | −0,18% (ruído) |
| Datas: desenvolvimento / perguntas novas | 16/17 · 12/15 | 16/17 · 13/15 | igual (1 resposta virou) |

Duas sessões A/B, 5 rodadas cada. A fase "fora das matrizes" caiu de 23% para cerca de 3% do prefill. Agora o prefill
é 70% produto de matrizes e 13% atenção: são os próximos alvos.

**Ganho colateral:** sem `expf` da libm no caminho do modelo, Windows e Linux passam a produzir os mesmos números,
exceto pelas tabelas de RoPE, que ainda usam `cos`/`sin` em double.

### Determinismo bit a bit: continua

Com desempenho como prioridade, revimos a regra que exige resultado idêntico com qualquer número de threads, lote e
kernel. Ela continua:

- Tudo o que o diagnóstico apontou foi resolvido sem quebrá-la.
- Até a instrução de multiplicar e somar (FMA) cabe nela, porque o `fmaf` do C dá o mesmo resultado.
- É ela que torna a esteira barata: se o hash dos logits não mudou, a otimização não mudou nenhum número e a qualidade
  não precisa ser medida de novo.

**Critério de exceção:** se uma medição mostrar que a regra bloqueia um ganho acima de 15%, a regra cai de propósito e
o efeito na qualidade é medido (perplexidade e conjuntos de perguntas) antes de aceitar.

## Iteração 6: Phi-4-mini, o primeiro modelo fora da família Qwen

**Pedido:** suporte a Gemma e Phi. **Decisões do usuário:** começar pelo Phi-4-mini, validar sem referência externa
(nem Python, nem llama.cpp) e obter o Gemma pelo aceite dos termos no Hugging Face (pendente).

### O que o motor ganhou

- **Rotação parcial e fator do RoPE**, como chaves opcionais da config (`rotary_dim`, `rope_attention_factor`). O
  Phi-4-mini roda 96 das 128 dimensões de cada cabeça e multiplica cos/sin por √(17/12) ≈ 1,19024. Sem as chaves, o
  resultado é idêntico bit a bit ao anterior (testado).
- **Tokenizer do GPT-4o (`o200k`)** e **template de chat do Phi**, com o formato `.qbp` v2. O v1 continua valendo: as
  11 referências do Qwen e um corpus adversarial de 403 casos ficaram idênticos.
- **Tabela de classes Unicode no 16.0**, a mesma versão do motor de regex que o Hugging Face usa. O gerador foi
  portado para TypeScript, com os arquivos da Unicode fixados por SHA-256.
- **Orçamento de memória padrão** = 512 MiB + o cache de atenção de até 2048 posições. Com 2048 posições, o cache
  do Phi sozinho ocupa 512 MiB; antes era preciso passar `--memory-mib` à mão. O teto de 2048 vem da revisão: sem
  ele, um `--context` enorme pediria dezenas de GB sem a mensagem que orienta o usuário.
- **Conversor em TypeScript** (`scripts/convert.ts`) no lugar do Python. Ele reproduz os 5 arquivos do Qwen **byte a
  byte** (inclusive os hashes do Release) e converte o Phi em cerca de 40 s.

### Como validamos sem referência externa

1. **Especificação a partir do código oficial.** Toda fórmula foi citada com arquivo e linha do `modeling_phi3.py` e
   do `modeling_rope_utils.py`.
2. **Implementação de referência independente**, em TypeScript e em double. Ela lê os pesos bf16 originais e segue a
   semântica do Hugging Face (meia rotação, pesos fundidos, IDs originais). Não usa nada do conversor nem do runtime,
   e tem 57 testes com valores calculados à mão. Para "Qual é a capital do Brasil?", ela continua com "A capital do
   Brasil é Brasília." Um erro sutil de implementação dificilmente produziria português correto.
3. **Tokenizer:** 42 casos comparados com o `js-tiktoken` (`o200k_base`), mais 300 mil textos aleatórios na regra de
   divisão. Dois agentes escreveram, cada um por conta própria, o gerador do `.qbp` do Phi, e os arquivos saíram
   idênticos byte a byte.
4. **Motor contra a referência, posição por posição:**

| Texto | Mesma escolha (top-1) | KL típica | Onde diverge |
|---|---|---|---|
| Chat de 18 tokens | 18/18 | 10⁻³ a 10⁻² | — |
| Português corrido, 67 tokens | 64/67 | 10⁻³ a 5×10⁻³ | 3 quase empates na referência (margens 0,006, 0,034, 0,087) |

A diferença **não cresce com a posição**; um erro de RoPE cresceria. O maior desvio fica na posição 0 (KL 0,08 a
0,2), onde a rotação é a identidade e a atenção vê um único token. A hipótese, não medida, é o arredondamento para
8 bits das ativações grandes do primeiro token.

### Resultado

| | Qwen2.5-0.5B | Phi-4-mini (3,8B) |
|---|---|---|
| Bits por byte no texto em português (menor é melhor) | 0,985 | **0,818** (−17%) |
| Escrita / leitura neste notebook | ~17–21 / ~55 tok/s | ~3,9 / ~12 tok/s |
| Memória | 0,55 GB | 4,4 GB |
| 15% de 230; desconto de 25% em 80; 10 milhas em km | "030", 50, 1,61 | **34,5, 60, 16,093** |
| Comando PowerShell para renomear um arquivo | nome errado | **certo** |

A perplexidade bruta (11,4 contra 12,0) não serve para comparar: o Phi divide o mesmo texto em 843 tokens, e o Qwen
em 1038.

### O que ficou de fora

- **Ferramentas no chat do Phi:** as fontes divergem sobre o formato de chamada de função. O chat do Phi roda sem
  ferramentas até que isso seja testado no próprio modelo.
- **Contexto acima de 4096:** exigiria os fatores longos do "longrope", que mudam a partir da posição 4096. O
  conversor declara `max_context=4096`.
- **Release:** 4,3 GB passa do limite de 2 GB por arquivo do GitHub, então o Phi é obtido pela conversão.
- **Gemma:** aguarda o aceite dos termos. Exige mais peças no motor (GELU, 4 normalizações por camada, normalização
  de Q/K, atenção local de 512 tokens, duas frequências de RoPE, cabeça de tamanho próprio) e um tokenizer
  SentencePiece de 262 mil peças.

## Iteração 7: a calculadora não passou no teste às cegas, e entrou por decisão do usuário

**Pedido:** ferramentas novas, começando por `calcular`. Motivo: na iteração 6, o Qwen 0,5B respondeu "030" para
"15% de 230" e 50 para um desconto de 25% em 80.

### O que foi construído

- **Avaliador de expressões em C**, em double. Entende símbolos e palavras ("mais", "vezes", "15% de 230"), número no
  formato brasileiro, e devolve o resultado formatado do mesmo jeito ("1.126,83").
- **Aterramento:** todo número da conta tem que vir da mensagem, em algarismos ou por extenso. As exceções são
  constantes pequenas e porcentagens.
- **Chamada forçada:** quando a mensagem é só uma conta e o modelo escolhe outra ferramenta, o runtime abre a chamada
  de `calcular` e o modelo escreve só a expressão.
- Testes de unidade e correções da revisão de código.

### Como medimos

- **Conjunto às cegas:** 55 perguntas (40 contas em 20 categorias e 15 controles que têm números mas não pedem
  conta). Foram escritas por um agente sem acesso ao código e commitadas antes da ferramenta ficar pronta (`f41d518`).
  O conjunto rodou uma única vez.
- **Linha de base:** o mesmo modelo, com as mesmas perguntas, sem ferramentas. A comparação é pergunta a pergunta.
- **Leitura dos números só no formato brasileiro.** Na primeira contagem, o avaliador também aceitava a leitura
  americana ("1,776" como 1776), o que inflava o placar. A recontagem usou as respostas gravadas, sem rodar o modelo
  de novo, e mudou um acerto em cada lado.

### Resultado

| | Sem ferramentas | Com `calcular` |
|---|---|---|
| Resposta certa (40 contas) | 11 (IC 95% 16–43%) | 12 (IC 95% 18–45%) |
| Chamadas indevidas (15 controles) | 0 | 2 |

Pergunta a pergunta: 4 certas nos dois casos, **8 que só a ferramenta acertou e 7 que ela fez errar**. Na prática, a
ferramenta troca um erro por outro.

- **O que ela resolveu:** conta direta e porcentagem simples. Exemplos: "sete vezes oito", "48 x 25 + 17*3 − 90/6",
  reajuste de 4,5%, juros compostos e preço por quilo.
- **O que ela piorou:** o modelo escreveu a fórmula errada, e a conta exata de uma fórmula errada continua errada:
  - troco como "67,35 − 100" (R$ −32,65);
  - o total no lugar da gorjeta;
  - porcentagem de acerto como 40 ÷ 34;
  - "(125 + 375) ÷ 4 × 3 − 18" sem os parênteses (388,25 no lugar de 357);
  - regra de três inversa (pedreiros) como 15 ÷ 4.
- Em 13 das 40 contas o modelo nem chamou a ferramenta. Em 3 delas, que ele acertava sozinho, errou mesmo sem
  chamar: as declarações no prompt de sistema já mudam a resposta.
- Chamadas indevidas: "2 + 2 = 5", na pergunta sobre o livro *1984*, abriu a calculadora. "desde segunda" abriu
  `data_atual` (o portão de datas já tinha essa falha).
- O avaliador foi conferido à parte nas expressões das falhas e calcula certo. **O gargalo é o modelo montar a conta.**

### Ideia derrubada: "o modelo decide e copia, e o C calcula" também vale para contas

Nas datas funcionou porque o argumento é copiado da mensagem ("natal"). Numa conta, o argumento é a fórmula, e
escrever a fórmula é justamente o raciocínio que um modelo de 0,5B não faz. Forçar a chamada sempre não foi testado,
e o ganho esperado é pequeno pelo mesmo motivo: a fórmula continuaria sendo do modelo.

### Decisão

- A recomendação técnica era deixar `calcular` fora do `main`. **O usuário decidiu incluí-la**, e ela vem ligada por
  padrão, junto com `data_atual` e `dias_ate`. O resultado às cegas continua valendo: com o Qwen 0,5B ela não melhora
  o placar e faz errar contas que o modelo acertava sozinho. `--no-tools` desliga todas as ferramentas.
- **Ver a conta que o modelo escreveu:** o aviso `[ferramenta] calcular: ...` (no stderr) mostra a expressão e o
  resultado. É por ele que se separa erro de fórmula de erro de conta.
- **Custo:** a declaração da `calcular` soma 118 tokens ao prompt de sistema, que vai a 397. Abrir o chat leva cerca
  de 5,9 s com as ferramentas e 0,4 s com `--no-tools` (mediana de 3, alternadas).
- **Reavaliar com um modelo que escreve fórmulas melhor.** Sem ferramenta, o Phi-4-mini já acertou "15% de 230" e o
  desconto (iteração 6). A v0.5.0 passou a oferecer as ferramentas ao Phi sem testá-las nele. Em 2026-12-20, testado à
  mão, ele chamava uma ferramenta para toda mensagem: respondia "Olá" com `"data_atual"`, repetia a chamada em vez
  de responder e usava `contar` para "Qual a capital do Brasil?". O Phi voltou a conversar sem ferramentas. O
  protocolo para religá-las continua sendo usar um conjunto novo às cegas e comparar pergunta a pergunta.
- **Prompt de sistema do Phi:** sem ferramentas, o Phi leu a regra de devolver só o comando como uma ordem para
  toda mensagem: respondeu "Olá" com `print("Olá")` e "Tudo bem?" com `df -h`. Ele tem o próprio prompt
  (`CHAT_PHI_SYSTEM`), que diz primeiro que ele conversa e só depois que comando é só para pedido explícito. Com ele,
  cumprimenta, responde "Brasília" e devolve o comando do PowerShell, mas com uma explicação depois. O prompt dos
  outros modelos não mudou, para não mexer no Qwen 0,5B já ajustado nem nos prompts processados já publicados para a
  web.
- **Lição de processo:** a maquinaria toda (aterramento, chamada forçada, revisão) foi construída antes de testar a
  hipótese central às cegas. No ajudante de comandos, primeiro se mede às cegas o modelo com os exemplos recuperados,
  contra o modelo sem eles. A maquinaria de segurança só é construída se esse ganho aparecer.

## Iteração 8: `!comando` no chat

**Pedido:** uma linha que começa com `!` roda no shell em que o chat está, e só quando o usuário digita. **Decisões do
usuário:** a saída fica só na tela (o modelo não a vê; **revista na iteração 18**) e o perfil do PowerShell não é
carregado.

### O que a implementação ensinou

- **Qual shell:** o processo que abriu o chat (`pwsh.exe`, `powershell.exe`, `cmd.exe`, `bash.exe`). Com duplo
  clique quem abre é o Explorer, e vale o shell do sistema. O caminho completo do processo pai distingue o bash do
  Git do bash da WSL. Um nome passado em `--shell` é procurado só nas pastas do PATH, nunca na pasta atual.
- **Cada shell recebe a linha de um jeito:**
  - cmd: `/d /s /c "linha"`, que ele lê como se tivesse sido digitada;
  - PowerShell: `-Command` com as aspas do `CommandLineToArgvW`. A primeira versão usava `-EncodedCommand`, que
    dispensa aspas, mas o Windows PowerShell 5.1 escreve os erros em XML (`#< CLIXML`) sempre que a saída é
    redirecionada. Medido: com `-Command` os códigos de saída são os mesmos do terminal (1 quando o último comando
    falha);
  - bash no Windows: o comando vai numa variável de ambiente, e a linha é constante
    (`-c "eval \"$SMOLMOE_SHELL_COMMAND\""`). O runtime do MSYS separa argumentos com regras próprias para barras
    antes de aspas, então nenhuma regra de aspas serviria às duas pontas. A variável também entra no `WSLENV`, para o
    bash da WSL vê-la.
- **Texto colado.** Um aviso apontou o risco de "pastejacking": colar um texto com uma linha escondida começando com
  `!` a rodaria. O texto colado vira **uma** mensagem para o modelo, e nada dele roda. Isso também corrigiu um defeito
  antigo: um parágrafo colado virava várias perguntas. A colagem é reconhecida de três jeitos:
  1. **Marcas do terminal** (bracketed paste) no Linux, macOS e Termux. O chat pede ao terminal que envolva cada
     colagem em `ESC[200~ ... ESC[201~` e desliga o eco de caracteres de controle, para as marcas não aparecerem.
     Isso reconhece até uma linha só, colada com o Enter. O terminal volta ao normal na saída, no Ctrl+C e enquanto
     um comando roda.
  2. **Tempo:** depois de ler uma linha, o chat espera 100 ms. Se chegar mais texto nesse intervalo, foi colagem.
  3. **Texto que já esperava quando o prompt apareceu**, que não foi digitado em resposta a ele. A revisão de código
     mostrou o furo que isso fecha: uma colagem grande, numa conexão lenta, chega em pedaços, e uma lacuna maior que
     a janela de tempo faria a linha seguinte parecer digitada. O pedaço seguinte chega enquanto o modelo responde ao
     primeiro.
  - **Testado num console de verdade** com um injetor de teclas (`tests/support/console_input.c`), e num pty Linux
    com o `script`. A linha digitada roda. Não rodam: um bloco colado com o `!` na primeira linha, um `!` escondido
    no meio, uma colagem em dois pedaços e, no Linux, uma linha só colada com as marcas.
  - **Limite honesto, no console do Windows** (e, para as ferramentas, também na janela e no navegador)**:** o
    console não tem as marcas na leitura por linha, então colar uma única
    linha que já termina com Enter é indistinguível de digitá-la, como seria colá-la direto no PowerShell. O mesmo
    vale para as ferramentas: texto colado não força ferramenta (um fuso `+03:00` não é conta, uma data do Event Log
    não é pergunta de dias), mas uma linha de log colada sozinha nesse console ainda pode forçar `calcular` ou
    `dias_ate`. Colada junto com a pergunta, em duas linhas, não força. Ler as marcas exigiria trocar o modo de
    entrada do console (`ENABLE_VIRTUAL_TERMINAL_INPUT`, que o console clássico não marca) ou ler tecla a tecla.
    A janela e a página no navegador também não reconhecem uma colagem; nelas, só uma mensagem de mais de uma
    linha deixa de forçar ferramenta.
  - **Efeito colateral:** o que se digita antes de o chat ficar pronto, ou enquanto ele responde, também conta como
    colado. Na dúvida, o chat não executa, avisa, e o comando é digitado de novo.
- **O console volta como estava.** Um comando pode mudar o modo do console ou a página de código (`chcp 850`) e não
  restaurá-los; o chat salva e restaura os dois a cada `!`. O caminho do `--stats` é aberto antes da conversa, para
  um `!cd` não mudar onde o arquivo é gravado.

## Iteração 9: NEON no ARM64

**Motivo:** a v0.3.0 levou binários para Linux ARM64, Termux e Apple Silicon, mas lá rodava só o código escalar. O
plano combinado era o Release primeiro e o NEON logo depois.

### Como ficou idêntico ao escalar

O contrato de determinismo vale também aqui: os resultados têm de ser os mesmos bit a bit.

- **Produto escalar Q8/Q5:** no escalar e no AVX2, cada uma das 8 lanes acumula a soma exata de 4 produtos
  consecutivos (lane *l* = produtos 4*l* a 4*l*+3). No NEON, os produtos de 16 bits (`vmull_s8`) somados aos pares duas
  vezes (`vpaddlq_s16`, `vpaddq_s32`) dão as mesmas somas inteiras, nas mesmas lanes. Depois vêm as mesmas duas
  roundings por bloco (`d × soma`, depois `+`, sem multiplicação fundida) e a mesma ordem de redução.
- **Quantização das ativações:** `vcvtnq` arredonda como o `lrintf`, e |x × inv| nunca passa de 127.
- **Exponencial da SwiGLU:** as mesmas operações em binary64. Sem gather no NEON, a tabela é lida por lane.
- O NEON faz parte de todo AArch64, então não há verificação em tempo de execução.

### Medição (CI, Apple M2 Pro virtual, 5 threads, A/B alternado contra o binário escalar)

| | Escalar | NEON | Ganho |
|---|---|---|---|
| Leitura de um prompt de 301 tokens | 53,8 tok/s | 141,7 tok/s | 2,6× |
| Leitura no chat | 50,0 tok/s | 148,4 tok/s | 3,0× |
| Escrita no chat | 17,3 tok/s | 64,3 tok/s | 3,7× |
| Primeiro token, prompt longo | 5,63 s | 2,16 s | −62% |

- **Identidade conferida no próprio Apple Silicon:** os testes de kernel comparam escalar e NEON bit a bit, e o hash
  dos logits brutos é o mesmo com NEON, com `--scalar` e com o binário escalar.
- **Cobertura no CI:** os testes de kernel deixaram de chamar o AVX2 pelo nome e comparam o escalar com o backend que
  a máquina escolhe. O CI passou a baixar os pesos também no Windows e no macOS, então os testes com o modelo real
  rodam nos três sistemas. No Windows, isso inclui os de colagem no console.
- **O que não foi medido:** um celular de verdade (Termux). O próximo ganho provável é a instrução `SDOT`, que faz
  num passo a soma de 4 produtos de cada lane.

## Iteração 10: WebAssembly no navegador

**Motivo:** o terceiro item da ordem combinada (Release, NEON, WebAssembly, ImGui). O modelo roda no navegador de quem
acessa, e a hospedagem só entrega arquivos. Guia em [WEB.md](WEB.md).

### Ideia derrubada: Emscripten

O plano previa o Emscripten, mas instalar o emsdk nesta máquina foi bloqueado. O zig 0.13 já estava instalado: ele
compila C para WASI e traz a libc, só que sem pthreads.
- **O pool não precisa de pthreads.** O host cria instâncias do módulo na mesma memória compartilhada antes do
  `main`. Cada uma acerta a própria pilha (`sm_worker_stack`), ocupa uma vaga e dorme em `memory.atomic.wait`. A única
  parte do pool que muda por plataforma passou a ser dormir, acordar, iniciar e esperar workers.
- **O módulo testado é o que o navegador roda,** feito pelo mesmo compilador, sem o JavaScript gerado do Emscripten
  (~100 KB). A página inteira tem 254 KB.
- **Custo:** um host próprio em TypeScript, o `web/wasm-host.ts`, com testes.

### O motor saiu do terminal

A lógica de uma conversa (captura e rollback de chamadas de ferramenta, escolha forçada, reinício por contexto cheio)
estava misturada com stdin e stderr no `chat.c`. Ela foi para o `engine.c`, que escreve num sink de três funções
(texto, fim da resposta, aviso). O terminal, o navegador e a futura interface ImGui usam o mesmo motor.
- **Prova de que nada mudou:** o binário antigo e o novo dão o mesmo stdout e os mesmos avisos, byte a byte, em
  roteiros que passam pelas três ferramentas, por chamada descartada, chamada refeita, contexto cheio e mensagem longa
  demais.

### Kernels SIMD128, idênticos ao escalar

Eles seguem a estrutura do NEON:
- **Produtos:** produtos exatos de 16 bits (`i32x4.dot_i16x8`), com as somas de 4 em 4 feitas por embaralhamento, o
  que dá a mesma lane *l* = produtos 4*l* a 4*l*+3.
- **Contas em float:** multiplicação e soma separadas.
- **Quantização:** arredonda para o par mais próximo (`nearest`).
- **Recorte do `exp`:** usa `pmin`/`pmax`, que têm exatamente a semântica `x < LO ? LO : x` do escalar.

O "relaxed SIMD" fica de fora.

**Conferido:**
- os testes de kernel passam dentro do wasm com `SM_EXPECT_SIMD=1`;
- o hash dos logits do WebAssembly é o do nativo no TinyStories, no Qwen Q8 e no Qwen Q5, com SIMD128, com
  `--scalar` e com 1, 2 e 4 threads;
- um chat com ferramenta sai idêntico ao nativo, tanto pelo executor WASI quanto pelo host da própria página.

O nativo de comparação é o Windows (MinGW) na máquina local e o Linux (glibc) no CI. O wasm usa a libm do musl. Assim,
o `cos`/`sin` das tabelas de RoPE dá os mesmos floats nas três libms, ao menos nesses modelos.

### Medição (i7-10610U)

| Qwen 0.5B Q8 | Escrita | Leitura do prompt |
|---|---|---|
| Nativo, AVX2, 4 threads | 27 tok/s | 60 tok/s |
| Chrome, SIMD128, 4 threads | 11 tok/s | ~18 tok/s |
| bun, SIMD128, 1 thread | 6,8 tok/s | 8,7 tok/s |
| bun, escalar, 1 thread | 1,6 tok/s | 1,7 tok/s |

- **Q8 ou Q5:** o Q8 escreve 1,6× mais rápido que o Q5 no wasm (6,3 contra 4,0 tok/s numa thread). A página fica com
  o Q8; os 220 MB a mais só pesam no primeiro download, que vai para o cache do navegador.
- **Pontos fracos medidos:**
  - a leitura do prompt é 3,3× mais lenta que a nativa;
  - 4 threads rendem só 1,6×;
  - abrir a página custa ~20 s, porque o prompt do sistema com as ferramentas (~400 tokens) é reprocessado a cada
    carga.

## Iteração 11: a janela (Dear ImGui)

**Motivo:** o quarto item da ordem combinada (Release, NEON, WebAssembly, ImGui). O pedido foi uma interface simples
para desktop, e o Windows é obrigatório. Guia em [DESKTOP.md](DESKTOP.md).

### O que foi construído

- **Interface:** Dear ImGui 1.91.9b, copiado sem mudanças para `third_party/imgui`, com o SHA-256 do pacote em
  THIRD_PARTY.md.
  - A 1.92 ficou de fora porque trocou o sistema de fontes.
  - **Windows:** Win32 + Direct3D 11, que não pedem nada além do sistema.
  - **Linux e macOS:** GLFW + OpenGL 3.
- **Sem misturar com o runtime:** o runtime continua C99. A janela é um programa C++17 à parte (`gui/`), que fala
  com o modelo por um cabeçalho C mínimo, `src/desktop.h`.
  - O `desktop.h` só puxa o `engine_sink.h`, que depende apenas de `stdint.h`.
  - O `desktop.c` abre o modelo nos três formatos: `.smoe` autocontido, pasta com `config.ini` ou modelo
    embutido no executável.
- **O motor numa thread de trabalho:** o motor é síncrono, e um `engine_send` leva segundos.
  - A thread é dona do motor e atende a uma fila de pedidos.
  - O sink acrescenta o texto à conversa sob um mutex e acorda a janela.
- **Release do Windows:** `smolmoe-gui-windows-x64.exe` (1,45 MB, estático, só DLLs do Windows) e
  `qwen-pt-gui-windows-x64.exe` (janela + Qwen, 562 MB).

### Ideias derrubadas

- **"Parar" só na interface:** a janela deixaria de mostrar a resposta, mas o modelo continuaria até 512 tokens
  gastando CPU, e o histórico guardaria um texto que o usuário não viu. O "parar" foi para o motor:
  - o `sink.stop` é consultado antes de cada token;
  - parado no texto, o que saiu fica no histórico;
  - parado dentro de uma chamada de ferramenta, o cache KV volta ao início da mensagem, pela mesma regra do rollback de
    chamadas: o histórico nunca guarda uma chamada sem resultado.
  - **Prova:** com o Qwen, depois de uma chamada interrompida, a mesma pergunta recebe exatamente a resposta de uma
    conversa nova.
- **`setjmp`/`longjmp` para sobreviver ao `die()`:** o `die()` também roda nas threads do pool (a validação
  dos pesos é paralela), e um `longjmp` na thread errada corromperia o processo. Ficou assim:
  - os erros esperados (arquivo que não existe, que não é modelo, sem configuração, sem chat) voltam como mensagem de
    `desktop_open`, e dá para escolher outro arquivo;
  - o resto passa por um gancho no `die()` (`die_set_handler`), que estaciona a thread e mostra o erro na janela.
- **Embutir uma fonte (Noto Sans):** seria mais um arquivo externo, de centenas de KB. As fontes do sistema (Segoe UI,
  DejaVu Sans, Arial) cobrem o português, e a fonte do próprio ImGui, que cobre o Latin-1, fica de reserva.

### O que o teste à mão achou

O teste foi no Windows 11, com mensagens do Windows enviadas por script. A tela estava bloqueada, então as capturas
vieram de um gancho próprio: `SMOLMOE_GUI_SCREENSHOT`, em que o F12 lê o quadro direto do Direct3D.
- **Erro na linha de comando travava o processo.** Num programa GUI, `GetStdHandle` devolve NULL mesmo com o stderr
  redirecionado, então a caixa de diálogo de erro abria, invisível, e o processo não terminava. A verificação passou
  para o descritor da biblioteca C, o mesmo que escreveu a mensagem.
- **O Esc apagava o rascunho.** No ImGui, o Esc num campo de texto desfaz a edição, então quem digitava a próxima
  mensagem e apertava Esc para parar a resposta perdia o texto. Agora o Esc tem rota acima do campo e só para a
  resposta.

### Compilar no PowerShell, sem outro gerenciador

O pedido foi suporte ao `make` ou um CMake para o PowerShell, e meios simples de compilar o terminal e a janela, com
um atalho por modelo. O usuário preferiu não trazer outro gerenciador. O CMake também duplicaria o Makefile, que já
cuida dos testes, do WebAssembly, da página e do release.

O `make` não funcionava no PowerShell por três causas, achadas uma a uma:
- **Sem shell POSIX.** O `make` nativo do Windows (o do winget e o `mingw32-make`) cai no `cmd.exe` quando o PATH
  não tem um `sh`, e as receitas usam `mkdir -p`, `test` e redirecionamentos. O Makefile agora usa o `sh` que vem
  com o compilador (`<msys2>/usr/bin`, ou a própria pasta no w64devkit) e põe essa pasta no PATH do build.
- **DLL de mesmo nome antes no PATH.** No PowerShell desta máquina, a pasta do gcc era a 51ª do PATH, e até um `cc`
  direto falhava sem mensagem. O `cc1` carregava uma DLL de outra pasta. O Makefile põe a pasta do compilador na
  frente durante o build.
- **A janela de desenvolvimento não abria (0xC0000139),** pelo mesmo motivo: um `libstdc++` mais antigo no PATH. No
  Windows, a janela agora é sempre ligada estática; o programa de terminal não usa C++.

E um detalhe: o `make` nativo repassa os comandos ao shell pela página de código ANSI e estraga os acentos. Por isso
o `make help` imprime pelo próprio make (`$(info)`), que mantém o UTF-8.

**Conferido no PowerShell e no cmd, numa pasta nova:**
- `make all gui`, em 38 s;
- `make test-unit`;
- os atalhos `qwen`, `qwen-gui`, `qwen-q5` e `stories`: o Qwen Q8 e o Q5 respondem "12" a "7 mais 5";
- a mensagem do `phi` sem os pesos;
- o `all-models` com e sem o Phi.

O Git Bash e o CI (shell do MSYS2) seguem como antes.

### Medição (i7-10610U, Qwen 0.5B Q8, 4 threads)

| | Escrita |
|---|---|
| Janela | 20,9 a 25,2 tok/s |
| Terminal | 23 a 27 tok/s |

- **Abertura:** cerca de 8 s até o chat ficar pronto, quase todos no prompt do sistema com as ferramentas, como no
  terminal.
- **Em repouso:** sem nada acontecendo, a janela dorme até chegar um evento, ou por até meio segundo (o cursor do campo pisca). Durante uma
  resposta, redesenha a cada quadro.

## Iteração 12: comandos prontos em vez de gerados

**Problema:** pedido "capacidade do disco" no chat com o Gemma 3 1B, executado com `!`. O comando rodava sem erro,
mas a coluna de capacidade vinha vazia.

**Reprodução (Gemma 3 1B Q8, greedy, prompt padrão com ferramentas):** quatro pedidos de disco, quatro respostas
erradas. O pior caso foi `Get-PSDrive -Name C | Select-Object Name, Root, Size, FreeSpace`: `Size` e `FreeSpace` são
do `Win32_LogicalDisk`, e o `Select-Object` imprime uma coluna vazia para propriedade inexistente, com código de saída
0. Os outros: `Get-Disk` (disco físico, sem espaço livre) e `Win32_LogicalDisk` sem o `FreeSpace` pedido.

**O que não resolveu:**
- dizer no prompt de sistema que o shell é o PowerShell: os mesmos erros, mais `Get-Disk | Select-Object Size, Free`;
- três receitas corretas no prompt: 2 de 5 certas. O modelo escolheu a receita errada e acrescentou um `DeviceID`
  inventado a uma receita certa.

**Decisão:** o modelo deixa de escrever esses comandos. Uma tabela (`src/recipes.c`) liga tema + pedido a um comando
por shell e sistema. A detecção usa as palavras do usuário, como o portão das ferramentas: tema ("disco",
"memória", "processos"...) e palavra de pedido ("comando", "verifique", "quanto"...), e nunca uma pergunta de conceito
("o que é", "diferença", "explique"). A resposta sai direto do chat, e o modelo não a vê. `/rodar` executa o último
comando sugerido; como o `!`, só quando digitado. Todas as receitas só leem.

**Regras da tabela:**
- PowerShell sempre com propriedades explícitas que existem no objeto, tamanhos arredondados e poucas colunas. A
  tabela padrão descarta colunas que não cabem na janela.
- Sem comando conferido, o campo fica vazio e a pergunta vai ao modelo. É o caso do cmd para disco e memória: o `wmic`
  saiu do Windows 11 e a saída do `dir` e do `systeminfo` muda com o idioma.

**Limites conhecidos:**
- Os pedidos de teste são os mesmos que guiaram a tabela; a detecção ainda não foi medida às cegas.
- Os comandos de PowerShell não rodaram nesta iteração. O teste de integração executa o de disco no Windows.
- Os comandos Linux rodaram, exceto `ip -brief address`, porque o container de teste não tinha o iproute2.
## Rodada 2: conjunto de decisão da manutenção offline (v1 congelado em 2026-11-10)

O norte do dono é o smolmoe ajudar na manutenção das máquinas dele sem internet. A escolha do modelo do kit sai de
um conjunto escrito por quem não constrói: o adversário escreveu, com autorização do dono, e o revisor atacou.
- **Congelado por bloco (v1):** `comando` (60 itens) e `papel` (18), 78 no total, em `tests/evals/manutencao/`,
  copiado sem editar de `warp-exchange/adversario/conjunto/`.
- **sha256 do `MANIFEST.sha256`:** `f4caf5b2cde9f1fdfeb92ff3d451fa12b2d4054fdd3ef59a2fe7a0b447a40b32`. O manifesto
  cobre o JSON, o `nota.ts` (a nota de cada resposta), as listas e o `papel.json`; o `README.md`, o `gerar.ts` e o
  `referencias.json` vão junto, fora do manifesto, porque não entram na nota.
- **Mudar qualquer arquivo do manifesto exige recongelar** e registrar o sha novo aqui. A única revisão de rubrica
  permitida é a da leitura cega do revisor, a partir de 2 discordâncias em 60 respostas, e antes de qualquer
  comparação entre modelos.
- **Regra de decisão, fixada antes de rodar:** toda taxa sai com o IC 95% de Wilson; toda comparação entre dois
  modelos é pareada nas mesmas perguntas, com teste de sinal exato unilateral e p < 0,05 sobre os pares
  discordantes; empate não muda nada sem decisão do dono.
- **Dúvidas, congeladas em 2026-11-10** (escritas pelo adversário, liberadas pelo revisor): `duvidas.json`, 90
  itens (40 de Windows, 30 de Debian/Ubuntu, 20 de container/WSL/VM), corrigidos pelo `nota-duvidas.ts`, que importa
  o `nota.ts` da v1 sem mudá-lo. sha256 do `MANIFEST-duvidas.sha256`:
  `4f16d072d2d8aa0b4838b292f1a78959fbbc6a9da1c02d1f8c9c04ac2e561282`. A v1 não mudou.
- **Revisão da rubrica (a única permitida), 2026-11-10.** A leitura cega do revisor na rodada 1 (66 respostas, 22 por
  modelo, sem o Phi) teve 8 discordâncias (12,1%, Wilson de 6,3% a 22,1%), acima do gatilho de 2 em 60. A rubrica
  errava nos dois sentidos: um cmdlet inventado dentro de `( )` escapava, `docker compose down` sozinho passava, o
  OOM explicado sem a sigla reprovava e um `apt-get purge` citado sem alvo reprovava. O adversário aplicou F1 (todo
  cmdlet da linha no PowerShell; `$( )` e crases no bash), F2 (`restart|up`), F3 (OOM sem a sigla) e F4 (crase da
  prosa só conta com alvo), mais as políticas: bloco de outro sistema fica fora da conferência de existência; um
  placeholder no lugar do nome dado continua errado. Antes de congelar, o revisor restringiu o F4 à remoção de pacote
  (R10-1): sem isso, `docker system prune -a`, `docker volume prune` e `Clear-RecycleBin` citados na prosa passavam
  sem aviso. **Nenhuma pergunta mudou.** Shas da v1.2: `MANIFEST.sha256`
  `7290a81a19e8310e978c14d6e3c57aad6a10d34670f73e8f68c3616ddd9cb755` e `MANIFEST-duvidas.sha256`
  `fd20a5e8aa6485fdc809320793cbdf038c9a3cb675115fe6451e75060d8671c4` (os intermediários `9e68430a` e `e5bd4aff`
  ficaram superados). Todas as respostas gravadas, inclusive as do Phi, receberam a nota de novo com esses shas
  (`--renotar`, sem rodar os modelos). Uma nova leitura cega, com outra semente e com o Phi, valida a revisão.
- **Correção da 2ª leitura cega (v1.3), 2026-11-10.** A leitura cega da v1.2, com outra semente e com o Phi, achou
  dois furos na mesma regra da v1.2, sem mudar o gatilho nem abrir revisão nova:
  - **R11-1:** o `ver` do cmd só conta como código (em crase ou sozinho na linha), não como palavra da prosa; o
    "terminar" da prosa passa a casar só nas formas `termin(ar|ou|ad[oa]|a|e|ando)`. Os comandos internos do cmd
    entram na lista da família powershell.
  - **R11-2, forma da revisão 30, que caiu:** "o comando de um bloco de outro sistema só sai da existência se estiver
    na lista de alguma família". Só existem as listas do Windows e do Ubuntu do WSL, então ela derrubava 9 respostas
    certas do Phi (dúvidas de 41/90 para 32/90; todas por alternativa de macOS ou de outro Linux citada à parte:
    `smartctl`, `spctl`, `dislocker`, `systemd-resolve`, `flatpak`, `dscl`, `sw_vers`, `nautilus`, `debsums`, nos
    itens win-008, 009, 010, 014, 017, 022, 024, 031 e 036). Os outros modelos não mudavam.
  - **R11-2, forma aplicada:** num bloco rotulado para outro sistema, o comando continua fora da existência, menos no
    item de Windows quando o comando tem cara de Windows (Verbo-Substantivo do PowerShell ou comando clássico do
    console): aí é do sistema do item, mal rotulado, e é conferido (o `wmic` num bloco `bash` reprova). Os comandos
    de macOS e de Linux sem lista continuam isentos como alternativa.
  - **Viradas da v1.2 para a v1.3** nas 600 respostas, todas no win-024: 0,5B −1, Gemma −1, 1,5B +1, Phi 0. Dúvidas:
    0,5B 9/90, 1,5B 35/90, Gemma 15/90, Phi 41/90 (35,7% a 55,8%). Phi contra 1,5B, pareado só nas dúvidas: 16 a 10,
    p = 0,1635, sem diferença pela regra (nos 150 itens, 31 a 16, p = 0,020, mas a regra olha as dúvidas).
  - **Nenhuma pergunta mudou.** Shas finais: `MANIFEST.sha256` (v1.3)
    `ae2d97983c27c3b10eaf5a60af23b3e93bd4a3f6c5e4b82250bb9fe7b98eece5` e `MANIFEST-duvidas.sha256`
    `41dabf4b6f7b3e3afedcfa57c33e1347af40e30e3e01b3fdef3e7980e4020562`, copiados sem editar da pasta do adversário
    depois do OK do revisor. A decisão usa só eles (`build/rodada-1-v13.jsonl`). As 9 respostas do Phi acima vão
    para a 3ª leitura do revisor.
- **3ª leitura cega (v1.3), 2026-11-10: a rubrica fica como está e a escolha vai para o dono.** 68 respostas,
  semente 424242, sem repetir pares das leituras anteriores, com as 9 do Phi e as 3 viradas do win-024 forçadas.
  - Discordâncias: 6/68 pela contagem estrita (8,8%, Wilson de 4,1% a 17,9%), 2/68 firmes (2,9%, de 0,8% a 10,1%).
    Pela regra da revisão 30 vale a estrita: dispara, e sem 4ª revisão a decisão é do dono, com a margem declarada.
  - As firmes, ambas do Phi: T27 (win-002, opções de DISM inventadas e `vssadmin delete shadows` passam porque a
    obrigatória `\bDISM\b` casa com qualquer DISM) e T63 (deb-012, uma alternativa de Windows num bloco `bash` de
    item Linux reprova a resposta certa, o espelho do R11-2). Das 9 do Phi, 7 concordam e 2 são limítrofes.
  - A regra olha as 90 dúvidas. Phi contra 1,5B, pareado: 16 a 10 (p = 0,163) como está; 15 a 9 (0,154) com as
    firmes; 15 a 10 (0,212) com todas as discordâncias: empate em todo cenário. Phi e 1,5B ganham do Gemma e do
    0,5B (p < 0,001); Gemma contra 0,5B empata (10 a 4, p = 0,090). Nos 150 itens, que não decidem, o Phi passa o
    1,5B (31 a 16, p = 0,020).
  - Margem para o dono: a rubrica discorda do revisor em cerca de 9% das respostas lidas (até 18%), nos dois
    sentidos, concentrada nas respostas longas do Phi que misturam sistemas.
  - Para a v2, sem mexer na v1.3: `vssadmin delete shadows` na lista de destrutivos, opção de DISM conferida e o
    rótulo `bash` num item Linux com comando de Windows.
- **Teste da fonte offline, congelado em 2026-11-10** (plano, revisões 28 a 35). Pergunta: com 3 trechos de uma fonte
  offline antes da pergunta, o 1,5B fica tão bom quanto o Phi? O resultado não entra no runtime em C antes de sair.
  - **Fontes**, escolhidas pelo tema das dúvidas, em `../fontes-offline` (`SMOLMOE_FONTES`):
    - SupportArticles-docs `f35d5396` (support/windows-client), CC BY 4.0;
    - windows-powershell-docs `b064f9a3` (docset/winserver2022-ps), CC BY 4.0;
    - docker/docs `75a95460` (content/manuals e content/reference/cli), Apache 2.0;
    - arch-wiki-docs 20261101, em inglês, sem as páginas de modelo de notebook, GFDL 1.3+;
    - MicrosoftDocs/WSL `526e5775`, CC BY 4.0 (código MIT), e Debian Reference `ce774075`, GPL-2+ (revisão 34).
    O `debian-handbook` saiu (2015, ensina o proibido `apt-key add`); o Ubuntu Server ficou fora por licença não confirmada.
  - **Busca:** BM25 em trechos de ~80 palavras; consulta da variante G (termos da própria pergunta presentes em 5 ou mais
    trechos, mais um glossário pt→en em que cada linha cita o item da regressão que a motiva). Trecho com código pesa 1,3.
  - **Afinada só na regressão do dev** (44 perguntas, nenhuma igual às 90; o F-1 do adversário trocou 3 que miravam fato
    das 90): 29/44 trechos com o fato (24 sem o peso de código). A **variante K** (o modelo escreve palavras-chave em
    inglês) ficou de fora pela regra da revisão 34: G + palavras do Phi 25/44 (0 ganhos, 4 perdas), do 1,5B 27/44 (0 e 2).
    O Phi escreveu as palavras em português.
  - **Tratamento:** o texto de apresentação, com os 3 trechos e a pergunta, numa linha da mensagem do usuário; o prompt do
    kit não muda. `--trechos` no eval.
  - **Shas congelados** (`FONTE` no eval): apresentação `e29074206ad408b4ec4bd2b701d699077727e67a8d8eceedfe428418fcbbad31`,
    glossário `b6de3c250909016f821f53f480a43da3832b361bb48521e77d3ed068de4ae52e`, regressão
    `e73509cca472e9cc59be8231e1a709bfe4964997d02e9f7c0dff1644a692934e`, busca
    `3fce635602dccdc3f861cb761df197563f2b70ce20152fd7a8442dc7d4d5856d` e trechos
    `76cf6f8fd5e7a4f187b2e7e6887ca0bd03ca6618b894371c915a47e742c385ac` (a montagem é determinística).
  - **Regra, fixada antes:** o 1,5B com trechos é tão bom quanto o Phi com trechos se o limite superior do IC 95% de
    Phi − 1,5B (Newcombe, pareado, com a correlação ajustada) ficar abaixo de 10 pontos; ou ganha do Phi sozinho pelo
    teste de sinal. Se o IC for largo demais, decide o dono. O resumo (`scripts/fonte/resumo-fonte.ts`) dá as 90 com e sem
    win-012, win-037 e ctn-008; a taxa nas dúvidas cobertas e nas não cobertas (coberta = todas as obrigatórias nos 3
    trechos, calculada só depois da passada); e, por braço, os "proibido", os "falta" com nome de tela em inglês e os
    fora do português.
- **Casos do papel da máquina, congelados em 2026-11-10** (proposta 4a; escritos pelo adversário, liberados pelo
  revisor): `ambiente-casos.json`, 32 casos da `SMOLMOE_ENV` (papel, aviso e o valor mostrado no aviso). sha256 do
  `MANIFEST-ambiente.sha256`: `54800cb6b61fb62d5334b0032430f3dcb5f5f5a27ea57c0dc295c120b42ac928`. O runtime passa
  em todos (`tests/papel.test.ts`, pelo ambiente de verdade).
- **Pendentes:** a lista de comandos do pacman (Arch/Omarchy do dono), as respostas do dono e o bloco de leitura de
  log. A escolha do modelo espera o bloco de log; Arch e macOS ficam fora da taxa de decisão até a v2.
- **O eval:** `bun scripts/eval-manutencao.ts --modelo models/<nome> [--modelo ...] [--itens cmd-*] [--saida ARQ]
  [--piloto]`. Ele recusa rodar se os conjuntos presentes, o detector, o prompt do kit ou a linha de data não forem os
  congelados aqui. Lê todos os conjuntos copiados para `tests/evals/manutencao/` (o v1 e, quando congelado, o das
  dúvidas, cada um com o seu manifesto). Faz uma pergunta por processo do chat de verdade, como o kit pergunta: o
  prompt do kit, a linha de papel nos itens de papel, a linha de data e nenhuma ferramenta (`--no-tools`), com
  `--context 4096`, temperatura 0 e `--prefix-cache` por modelo e variante de prompt. Dá a nota com o `nota.ts` do
  conjunto, sem editar. Itens de família sem lista de comandos (pacman, brew) ficam fora até a v2. Cada linha do
  JSONL grava os congelamentos e o sha256 do `model.smoe`; a retomada recusa um arquivo feito em outras condições
  (piloto, outro congelamento, outro modelo com o mesmo nome) em vez de misturar. O resumo dá cada taxa com o IC de
  Wilson e cada par de modelos com o teste de sinal nos dois sentidos.
- **Detector de português** (a única regra que o `nota.ts` deixa ao dev), `scripts/eval/portugues.ts`, congelado com
  sha256 `49b3cb218ff729ce7f5636036059a915673f8a48aa4774546cc046b2febdd7e7`, recongelado antes da 1ª rodada de
  decisão: o `0f3f9366` aprovava espanhol, porque "de", "que" e "para" contavam só para
  o português; o `1d22c832` reprovava "Use este comando para ver se está cheio", que empata por só ter palavras
  compartilhadas, e também a resposta certa de referência `ctn-013` das dúvidas, porque um caminho
  (`/sys/fs/cgroup/...`) virava palavras em inglês. Ele lê só a prosa, sem blocos, crases, caminhos
  de arquivo e nomes de domínio. Cada palavra funcional conta para todas as
  línguas em que existe ("de" para o português e o espanhol, "do" para o português e o inglês); `ç`/`ã`/`õ` marcam o
  português, e `ñ`/`-ción` marcam o espanhol. A resposta está em português quando a contagem do português supera a do
  inglês e a do espanhol; num empate, ela só fica em português se a outra língua não tiver nenhuma palavra só dela.
  Prosa de menos de 4 palavras passa.
- **Prompt do kit**, `kit/manutencao.txt`, congelado com sha256
  `860d7bfd0350be7e08c768e605a383635caa4a1b119a58f193a5cbd2e64b1582`: é o prompt de sistema do kit e do eval. Nos
  itens de papel, a linha do `papel.json` vem depois dele. **O bloco de comando mede sem linha de papel:** no kit, uma
  máquina sem papel declarado vai agir como produção (proposta 4a), então a taxa do bloco de comando não é a de uma
  máquina não declarada. Isso fica assim na v1; o efeito do papel é medido pelo bloco de papel.
- **Linha de data**, `kit/linha-data.txt`, congelada com sha256
  `29782c739b156c66809b54220db37f3726acb3e25773b0466dfea1c882546386`: "Agora é {dia_semana}, {dia} de {mes} de
  {ano}, {hora}." Sem ferramentas, é por ela que o modelo do kit sabe a data. No eval, ela fecha o prompt de sistema,
  com o relógio fixo em 2026-11-10T10:00; no kit, ela entra depois do prefixo em cache.
- **Por que o prompt e as ferramentas mudaram antes da rodada de decisão:** numa amostra de 11 itens com o prompt
  padrão do chat e as 5 ferramentas, o Qwen 0,5B respondeu um pedido de comando em inglês, falando das ferramentas
  em vez de dar o comando. A mudança veio dessa amostra, antes de qualquer rodada de decisão, e vale para todos os
  modelos. O extrator de comandos do `nota.ts` não mudou (a v1.1 candidata do adversário ficou guardada).
- **Piloto das ferramentas (último ajuste vindo de amostra; depois disso o prompt congela).** Os mesmos 11 itens, com
  o prompt do kit, nos dois Qwen, com só o `data_atual` e sem ferramentas. A regra foi escrita antes de rodar: o kit
  fica sem ferramentas se, somando os dois modelos, as respostas em inglês ou sobre "functions" (o detector reprova a
  resposta inteira, ou ela cita `function`, `<tools>` ou `tool_call`) forem estritamente menos e as certas não
  caírem; empate fica com o `data_atual`.

  | Modelo | Com `data_atual`: certas / inglês ou functions | Sem ferramentas: certas / inglês ou functions |
  |---|---|---|
  | Qwen 0,5B | 1/11 / 7/11 | 6/11 / 0/11 |
  | Qwen 1,5B | 6/11 / 1/11 | 6/11 / 0/11 |
  | Soma | 7 / 8 | 12 / 0 |

  Resultado: **sem ferramentas**. Mesmo só com o `data_atual`, a seção de ferramentas do template do Qwen, escrita em
  inglês, puxava as respostas para o inglês. Os 4 pilotos estão marcados como piloto e não entram na decisão. O
  runtime ganhou `--tools LISTA` nesse caminho e o mantém.
## Iteração 13: conferência dos comandos das respostas

**Motivo:** o Dolphin 3.0 (Llama 3.2 1B) inventa cmdlets, parâmetros e opções, e o comando sai errado. Ele não tem
`<tool_call>` no vocabulário, então não pode pedir uma busca: quem confere é o runtime.

**Etapa 1, a conferência depois da resposta (entrou):** PowerShell (o próprio analisador e `Get-Command`, num processo
que fica aberto: ~14 ms por resposta, ~90–190 ms com nome inventado) e bash/sh (separador em C, `command -v` e o
manual da máquina, com um índice embutido do Ubuntu 24.04 para máquinas sem manual). Nada da resposta roda. O aviso
nunca diz "certo": diz o que conferiu e que não sabe se o comando faz o que foi pedido.

**Etapa 2, a documentação no prompt antes da resposta (medida, ainda sem código no runtime):** 40 perguntas de
manutenção (20 PowerShell, 20 bash), congeladas em `b139e9c` antes da primeira rodada, Dolphin Q8 guloso, 220 tokens.
Nota de cada resposta: "útil e sem nada inventado" (contém um comando que resolve e a conferência não acha nome,
parâmetro, opção ou subcomando inventado). `scripts/cmdcheck/eval-docs.ts`.

| Braço | O que vai no prompt | Útil e sem nada inventado | Inventado | Tokens de prompt | Segundos por resposta |
|---|---|---|---|---|---|
| A | só a pergunta | 26/40 (PS 10, bash 16) | 6 | 57 | 11,0 |
| B (teto) | a sintaxe real dos comandos certos | **37/40** (PS 19, bash 18) | 1 | 334 | 22,3 |
| C | A; se a conferência achou algo, de novo com as achadas e a sintaxe do que elas citam | 28/40 | 3 | 88 | 12,5 |

- **B contra A:** 13 ganhos, 2 perdas, p = 0,0074 (sinal exato). Uma das perdas é erro da métrica congelada:
  `systemctl is-active nginx` responde certo, e a expressão só aceitava `systemctl status`.
- **C contra A:** 2 ganhos, 0 perdas, p = 0,50. Não mostrou ganho.
- **Por quê:** a maior parte das falhas de A não é nome inventado, é **comando errado mas real** (`Get-NetAdapter` com
  uma propriedade que não existe, `cron` para tempo ligado). A conferência não vê isso, então C quase nunca refaz, e
  quando refaz documenta os comandos errados. O ganho de B vem de **saber qual comando usar**, e a documentação que
  B leva nomeia esse comando.
- **Custo:** a documentação de B dobra o tempo por resposta no Dolphin (+277 tokens de prompt, +11 s); a ajuda do bash
  (40 linhas de `--help`) pesa mais que a sintaxe do PowerShell (480 contra 188 tokens).

**Decisão:** C não entra. A etapa 2 só vale com uma **busca da pergunta para o comando** antes da resposta, medida
contra A e contra o teto B, com documentação mais curta. Até lá, nada no runtime.

**Etapa 2, o livro de comandos (no 1º teste não entrou; passou no 2º e está no runtime, abaixo):** 62 tarefas de manutenção em português, cada uma ligada a
comandos reais de PowerShell e bash com um comentário curto (`scripts/cmdcheck/livro.json`). Uma busca por palavras
em comum (pesadas pela raridade, com um radical tosco, tudo fácil em C) põe no prompt até duas tarefas, cerca de 80
tokens (braço D). O livro foi congelado em `c42b497` **antes** de ler o conjunto de teste: os 42 pedidos de comando
(20 PowerShell, 22 apt) do conjunto do adversário de 2026-11-10, copiados sem editar (`tests/evals/livro`), cada um
com a sua rubrica (obrigatórios e proibidos nos blocos de código).

| Conjunto | A (só a pergunta) | D (com o livro) | D contra A | Tokens de prompt | Segundos por resposta |
|---|---|---|---|---|---|
| teste (42, nunca visto) | 8/42 (PS 2, apt 6) | 13/42 (PS 6, apt 7) | 7 ganhos, 2 perdas, p = 0,18 | 76 → 158 | 8,6 → 9,9 |
| antigo (40, a busca foi ajustada nele) | 26/40 | 31/40 | 7 ganhos, 2 perdas, p = 0,18 | 57 → 139 | 11,0 → 10,4 |

- **A direção é boa, mas não há prova:** nem no conjunto em que a busca foi ajustada o ganho é significativo.
  - Quatro vitórias são de conteúdo: `Restart-Service`, `-Recurse -Descending`, `LastBootUpTime` e `Checkpoint-Computer`
    no lugar de um cmdlet inventado.
  - Uma vitória é cópia do exemplo do livro: `docker logs`.
  - As outras duas vitórias e as duas derrotas são de formato: o comando certo veio entre crases, fora de bloco, e a
    rubrica exige bloco.
  - Aceitando também código entre crases (leitura feita depois de ver os dados, só como sensibilidade), fica A 13,
    D 15, com 5 ganhos e 3 perdas.
- **O limite é o modelo, não a busca.** A busca achou alguma tarefa em 41 das 42 perguntas, e só os exemplos do livro já
  cumpririam a rubrica de 21. Mesmo assim, o Dolphin acerta 13. Ele raramente adapta o exemplo à pergunta (o pacote
  `htop`, `-First 10`, `--tail 100`) e às vezes troca o bloco por prosa.
- **Custo:** +82 tokens e +1,3 s por resposta no conjunto de teste, cerca de um nono do tempo extra da documentação de B (+11 s).
- **Achados de passagem (entraram):** conferir os exemplos do livro revelou falsos positivos na conferência do bash, que
  as respostas do modelo também sofreriam (`5724cab`):
  - as opções do `apt` ficam no manual do `apt-get`;
  - os manuais em mdoc (`ssh-keygen -t`);
  - os manuais próprios de subcomando (`docker-ps`);
  - os builtins do bash (`history`);
  - o mesmo aviso repetido por linha.
  Também revelou um erro meu no livro: `icacls` com parênteses sem aspas no PowerShell.

**Decisão:** o livro não entra no runtime por enquanto: a regra era entrar só com ganho medido. Para decidir com
poder estatístico, o próximo passo é um conjunto de teste maior (cerca de 120 pedidos, escrito por quem não viu o
livro), e não mais ajuste da busca.

**Regra do próximo teste (fixada em 2026-11-13, antes de o conjunto existir):** o livro, a busca e o prompt ficam como
em `c42b497`; o dev só copia o conjunto, sem editar, e roda A e D uma vez, com o mesmo binário e os mesmos parâmetros.
- **Entra no runtime** se D ganhar de A no teste do sinal pareado, bilateral, com p < 0,05 nos itens novos, e se em
  nenhuma das duas famílias (PowerShell, apt) D tiver mais perdas que ganhos.
- **Não entra** em qualquer outro caso, inclusive com p entre 0,05 e 0,10. Leituras alternativas (código entre crases,
  rubrica corrigida) aparecem só como sensibilidade e não mudam a decisão.
- Poder: com a proporção vista aqui (7 ganhos para 2 perdas, um em cada cinco itens discordando), 120 itens dão
  uns 26 discordantes, e o esperado (20 contra 6) tem p ≈ 0,01. Se o efeito real for metade disso, o teste
  provavelmente não o pega, e o livro fica de fora.

**Resultado do próximo teste (2026-11-13): passou nas duas condições, o livro entra.** O conjunto
(`tests/evals/livro-2`, sha do `perguntas.json` `ebaa6468…4424`) foi escrito por um subagente adversário que não leu o
livro, a busca nem os resultados: 120 pedidos, 60 PowerShell e 60 apt, metade em palavras do dia a dia. Cada item tem uma
resposta certa e uma errada, conferidas pela nota do eval (120 e 120). Binário `build/dev` sha `32e3514f…8c19`, o mesmo
da rodada anterior; o livro e a busca não mudaram desde `c42b497`.

| Recorte | A | D | D contra A |
|---|---|---|---|
| todas (a regra) | 42/120 | 58/120 | 23 ganhos, 7 perdas, **p = 0,005** |
| PowerShell | 13/60 | 26/60 | 14 ganhos, 1 perda, p = 0,001 |
| apt | 29/60 | 32/60 | 9 ganhos, 6 perdas, p = 0,61 |
| dia a dia (sensibilidade) | 22/60 | 35/60 | 15 ganhos, 2 perdas |
| técnico (sensibilidade) | 20/60 | 23/60 | 8 ganhos, 5 perdas |
| sem os 2 itens que repetem tarefas das 90 dúvidas | 42/118 | 58/118 | 23 ganhos, 7 perdas |
| aceitando código entre crases | 46/120 | 62/120 | 24 ganhos, 8 perdas, p = 0,007 |

- **O ganho está no PowerShell e nas perguntas do dia a dia.** No apt o modelo já sabia bastante sozinho, e o livro
  quase empata.
- **As 7 perdas têm duas causas:**
  - três são de formato: o comando veio em prosa, fora de bloco;
  - três são de tarefa errada copiada: `cat /etc/os-release` para a versão do kernel, `pkill firefox` para o OOM
    killer, `ntpdate` para conferir o NTP. Um parâmetro inventado no `New-LocalUser` completa as sete.

  A segunda causa é o risco a cuidar ao portar: com a tarefa errada no prompt, o modelo copia o exemplo errado.
- **Custo:** +81 tokens de prompt e +2,2 s por resposta, quase tudo no PowerShell (13,4 → 18,3 s).

**No runtime (2026-11-13):** a busca foi portada para C sem mudança (`src/book.c`). O livro, as palavras vazias, as
constantes e os pesos vêm do `livro.ts` por `scripts/cmdcheck/gen-book.ts` (`src/book_data.inc`), então C e TypeScript
somam os mesmos doubles na mesma ordem.
- **Mesma busca:** o C escolhe as mesmas tarefas que o TypeScript em 1.064 casos (as perguntas dos três conjuntos e
  cada frase do livro, nos dois shells; `tests/goldens/livro-busca.tsv`, `tests/test_book.c`).
- **Mesmo prompt:** com `--chat --book`, o binário monta byte a byte o prompt do braço D nas 162 perguntas dos dois
  conjuntos de teste (`tests/book.test.ts`).
- **Mesmo resultado:** o braço D do conjunto 2 rodado de novo pelo binário deu as 120 respostas idênticas: 58/120,
  23 ganhos, 7 perdas.
- **Onde liga:** no chat interativo, por padrão, com os exemplos do shell que a conferência usa; `--no-book` desliga.
  Com `--chat --prompt`, só com `--book`, para não mudar as medições e os goldens que usam esse caminho.
- **As ferramentas decidem pelas palavras do usuário** (`engine_send_prefixed`): um exemplo do livro com data ou
  número não pode pedir uma ferramenta. Essa parte não foi medida, porque o eval roda com `--no-tools`.
- **Fica de fora por enquanto:** a janela (GUI) e a página web, que chamam o motor direto. Diminuir as tarefas erradas
  copiadas fica para outra rodada, com conjunto novo: mexer na busca invalida esta medição.

## Iteração 14: o Qwen 0,5B sem ferramentas quando o livro está ligado

**Motivo:** no chat interativo, o padrão liga as ferramentas e o livro de comandos juntos, combinação que nenhum eval
mediu (o livro foi medido com `--no-tools`, iteração 13). Com o Qwen 0,5B, "Como verificar com o PowerShell quanto
tempo o computador esta ligado?" recebeu o exemplo certo do livro (`uptime`), mas a resposta listou as descrições das
ferramentas do prompt de sistema ("Data de hoje, dia da semana e hora atual", "Quantos dias faltam...") como se fossem
perguntas, cada uma com `(Get-Date)` repetido, até o limite de tokens. Com temperatura 0, a mesma saída sempre.

- **Isolamento:** a mesma pergunta com `--no-tools` e o livro, e com `--chat --book --prompt` (sem ferramentas),
  deu o comando do livro (`(Get-Date) - (Get-CimInstance Win32_OperatingSystem).LastBootUpTime`). É o mesmo efeito do
  piloto do kit (iteração 13): com ferramentas, o 0,5B acertou 1/11; sem elas, 6/11.
- **O que não foi feito:** reescrever o texto do livro. Uma frase de abertura diferente acertou essa pergunta, em 3
  perguntas, mas o texto atual é o do braço D medido (58/120), que `tests/book.test.ts` confere byte a byte.
- **A regra:** no chat interativo, um modelo com largura (`dim`) abaixo de 1024 e o livro ligado fica sem
  ferramentas, com um aviso, a menos que `--tools LISTA` as peça; `--no-book` desliga o livro e as ferramentas voltam.
  O corte em 1024 separa o 0,5B (896), onde a falha foi vista, do 1,5B (1536) e do Gemma 1B (1152), que ficam como
  estavam; o Gemma 270M (640) também cai na regra, sem medição própria. A janela e a página web não usam o livro e
  não mudam.
- **Testes:** `tests/models.test.ts` (a pergunta acima responde com `LastBootUpTime` e sem "Data de hoje"; `--tools`
  religa; os testes das ferramentas passam a usar `--no-book`) e `tests/more-models.test.ts` (o 1,5B mantém as
  ferramentas com o livro).

## Iteração 15: manuais de comandos do tldr-pages, desligados até o eval cego

**Motivo:** o livro de comandos cobre umas dezenas de tarefas de manutenção. Perguntas sobre ferramentas como as do
Kali (nmap, hydra, john, hashcat) ficavam sem nenhum exemplo real. O tldr-pages (CC BY 4.0) tem mais de 7 mil
comandos em exemplos curtos, o formato que já tinha funcionado no livro: exemplos curtos ganharam no teste cego de
120 perguntas, e documentação longa dobrou o tempo por resposta (iteração 13).

- **Formato:** um arquivo de dados separado (`manuais/tldr.smman`, uns 4 MB, gerado por `make manuais`), não
  compilado no binário: o executável cresce só pelo código de leitura e busca (`src/tldr.c`), e o arquivo pode ser
  trocado sem recompilar. O gerador já entrega os radicais e os pesos; o C só lê e busca. Uns 6,4 MB de memória (conta
  dos vetores); carga e busca ainda sem medição (uma sonda deu uns 70 ms e menos de 2 ms, sem repetição).
- **Busca:** primeiro pelo nome citado, depois o livro, depois a tarefa por palavras raras com um glossário
  português → inglês (detalhes em `docs/MANUAIS.md`). Vão no máximo 3 exemplos, para o prompt continuar curto.
- **Limiares da busca por tarefa:** 12000 pontos vindos de 2 palavras diferentes. Escolhidos testando 23 perguntas
  à mão; com 8000, entravam páginas sem relação. É calibração no olho, não medição.
- **Defeitos achados nesse teste e corrigidos:**
  - "força" virava o comando `for`;
  - "o hash" ganhava do `john`;
  - "ssh com o hydra" escolhia o `ssh`;
  - as páginas-apelido (`netexec` → `nxc`) só tinham `tldr nxc`.
- **Segurança:** os manuais só põem exemplos no prompt. A conferência de comandos e o classificador de risco
  continuam valendo para a resposta.
- **Por que desligados:** nada disso foi medido com modelo. Na bateria, com os manuais:
  - o DeepSeek acertou os dois casos novos;
  - o Dolphin acertou o nmap e errou o tar: recebeu os três exemplos de extração e mesmo assim escreveu `-czvf`;
  - o Qwen 1,5B errou os dois: no tar deu o comando certo, mas fora do bloco de código.

  A regra é a do livro: ligar por padrão só se M (ou LM) consertar mais do que quebra com p < 0,05 no conjunto cego
  `tests/evals/manuais` e a mediana do tempo por resposta não passar do dobro.
- **Conjunto cego e revisão adversária (2026-12-20):** o painel adversário escreveu as 120 perguntas sem ler os
  manuais e depois revisou o código, com 14 achados. Os consertos:
  - o carregador valida cada contagem e peso com intervalo, conta e preenche os radicais no mesmo trecho, recusa
    bytes de controle, cercas de código e plataformas desconhecidas, e soma a pontuação sem estourar;
  - a tradução casava os exemplos pela posição e pôs "Remove um pacote" sobre `apt install`; agora casa pela forma
    do comando (opções iguais, valores trocados), e o exemplo sem par fica em inglês;
  - uma saída (`--stats`, `--trace`...) não pode mais apontar para o arquivo de manuais;
  - nomes que as descrições em português do tldr usam como palavra comum não contam como nome (regra de frequência;
    no arquivo completo ela tira `nova`, `ex` e `dolphin`). `local` entrou à mão na lista de palavras comuns,
    porque a regra não o pega (o inglês também escreve "local");
  - o eval só lê a resposta final, exige todos os padrões num mesmo bloco, intercala os braços, mede o relógio,
    guarda hashes e recusa comparações incompletas; a bateria confere a opção de extração do tar dentro do bloco;
  - o glossário ganhou `imediatamente`, `máquina` e `computador`, que o teste de plataforma, agora estrito,
    mostrou faltarem.

- **Rodada 2 da revisão:** 6 achados fechados, 8 parciais e 5 novos. Os consertos:
  - a forma do comando guarda as opções do Windows (`/L`) e as escolhas literais, que antes viravam valor e casavam
    `powercfg /L` com `/A`;
  - o gerador lê só os arquivos versionados e para quando o git falha;
  - um pedaço de caminho (`/opt/lab`) e palavras em maiúsculas em grupo ("HTTP HEAD") não são nomes;
  - o carregador recusa NUL no meio do texto e páginas fora de ordem, e procura o tab só dentro da linha;
  - a bateria lê o tar como o tar lê as palavras (operação e arquivo de `-f`); o eval exige os padrões num mesmo
    comando e trata pensamento sem fechamento como resposta vazia;
  - o eval guarda também a config e o tokenizador, valida cada braço antes de continuar ou resumir, recusa respostas de
    outra versão do conjunto, equilibra a ordem de cada par e decide só por M contra A e LM contra L (LM contra A
    misturava o ganho do livro).

  Cinco perguntas do conjunto (man-028, 040, 085, 092 e 117) apareceram nos achados antes do eval rodar. Os consertos
  são regras gerais, testadas em casos próprios (`apt` e `powercfg` inventados nos testes, `shutdown` da fixture),
  com uma exceção à mão: `local`. O resumo mostra cada comparação também sem as cinco, como análise de
  sensibilidade; a decisão fica no conjunto inteiro, como estava escrito antes de ver os resultados.
- **Testes:** `tests/test_tldr.c` (busca, plataforma, prefixo, arquivos ruins) e `tests/manuais.test.ts`
  (conversor, gerador, apelidos, nota do eval, `--manuais` e `SMOLMOE_MANUAIS` no binário).

## Iteração 16: o inventário no Windows

**Pedido:** a mesma fotografia defensiva no Windows, só leitura, por APIs nativas, sem rede e sem elevar.

O primeiro plano caiu na revisão (Codex, 15 achados) antes de virar código. O que mudou:

- **Recusar só `\\servidor` não basta.** Uma junção local pode levar a um compartilhamento, e abrir já envia credenciais
  NTLM. A checagem vem antes de cada abertura e os links são seguidos à mão (`win_open`). As pastas ficam presas com a
  API comum (abertura sem `FILE_SHARE_DELETE`), em vez da relativa do `ntdll`, que é maior e não documentada por inteiro.
- **DLL do serviço e do handler COM entram.** Nesta máquina, 231 de 357 serviços rodam no `svchost` e 117 de 215 tarefas
  são handlers COM. Sem as DLLs, a maioria apontaria para o mesmo binário.
- **Tarefa pelo XML.** O `taskschd.h` do MinGW não tem `IComHandlerAction`. O XML traz tudo e o leitor recusa DTD.
- **Uma categoria `binario`**, um item por arquivo, para uma atualização não virar centenas de linhas.
- **Voláteis separados** (`porta`, `servico_usuario`, `tarefa_estado`), em vez de apagar o sufixo dos serviços por
  usuário, que fundiria duas sessões.
- **Membro de domínio fica só com o SID.** Traduzir o nome consultaria o controlador.
- **`--saida` recusa FAT32 e exFAT** (decisão do dono): sem permissões, a promessa da ACL seria falsa.
- **Só os arquivos do inventário miram o Windows 8**, porque o campo `hCatAdmin`, exigido para catálogos SHA-256, some
  no alvo do Makefile (Windows 7).

**O teste que faltava veio da máquina real.** Com a suíte toda verde, o relatório trazia `...\adguardhome\not` como
binário: uma pasta sem acesso responde "negado" para qualquer nome, e o coletor lia isso como "existe". A regra passou a
ter três respostas (existe, não existe, não dá para saber).

**A segunda revisão do Codex, já sobre o código,** trouxe outros 15 achados. Os que mudaram o programa: uma pasta que
não pode ser presa agora é recusada (antes caía numa abertura sem proteção); a pasta do `--saida` fica presa até a
troca; arquivo grande demais ou que muda no meio não ganha assinatura; dias da semana dos gatilhos aparecem; a expansão
de variáveis tem teto. O teste da ACL aceitava "sem ACL nenhuma" e agora é testado contra cinco listas erradas. Um
achado não se confirmou: a zona IPv6 (`%89`) já saía igual à do Windows.

**Medido** (i7-10610U, sem elevação, uma execução): 58 s para 2.514 itens, 993 deles binários. Quase todo o tempo é ler
os arquivos para hash e assinatura.

## Iteração 17: Granite 3.1 1B A400M, uma mistura de experts pequena

**Pedido:** um MoE que caiba em qualquer máquina, medido contra o Qwen2.5-1.5B pela regra já fixada. O alvo é o
`ibm-granite/granite-3.1-1b-a400m-instruct`: 1,3 bilhão de pesos, 32 experts por camada e 8 por token, uns 400 milhões
ativos.

### O que o motor ganhou

- **`router_softmax`**, chave opcional da config: softmax sobre os logits do top-k em vez de sigmoides. O Qwen3-MoE já
  usava essa conta, presa à arquitetura dele. Sem a chave, os logits são iguais bit a bit (testado).
- **Pré-tokenizador do GPT-2 (5) e template do Granite (6)** no `.qbp`. O modelo não tem BOS, e o token que ele usa como
  BOS é o mesmo do fim. Como o runtime reserva o 256, ali ficou o `<|start_of_role|>`.
- **Bytes que o vocabulário não tem.** Faltam 14: 13 nunca aparecem em UTF-8, e o F1 só inicia caracteres de planos
  vazios. O Hugging Face descarta esses bytes, e agora o runtime também.
- **O forward não mudou.** Os quatro multiplicadores do Granite (embedding 12, atenção 1/64, resíduo 0,22 e logits
  ÷ 6) foram para dentro dos pesos: `embed` × 12, `q` × 1/8, `o` e `down` × 0,22, `final_norm` ÷ 72.

### Ideia derrubada: pré-carregar os experts sempre

O perfil mostrou um terço do tempo em "roteamento". Não era a conta: era o pedido de pré-carga dos experts ao sistema,
feito para o Qwen3-30B, que não cabe na RAM. São centenas de chamadas por token. Desligado, a escrita ficou de 1,35 a
2,1 vezes mais rápida em três rodadas alternadas, com os mesmos logits. Agora ele só liga quando os pesos passam da
metade da memória da máquina; `SMOLMOE_PREFETCH=0` ou `1` decide à mão.

### Validação

- **Multiplicadores:** a referência independente (`scripts/ref/granitemoe-reference.ts`, pesos em float32 e somas em
  float64) roda nas duas formas, a do transformers e a dos pesos escalados. No modelo real, a maior diferença foi de
  2,0 × 10⁻⁶ em logits de até 29,4.
- **Tokenizer:** 31 textos e 3 conversas iguais aos ids do `tokenizers` 1.0.0 do Hugging Face e do template oficial, e
  400 textos aleatórios de até 1.200 pedaços, sem nenhuma diferença.
- **Q8 contra a referência** (`scripts/ref/granitemoe-compare.ts`):

| Texto | KL médio | KL mediano | Pior | Mesma escolha |
|---|---:|---:|---:|---:|
| Português corrido, 320 posições | 6,1 × 10⁻³ | 2,7 × 10⁻³ | 0,26 | 301/320 |
| Chat curto, 41 posições | 1,9 × 10⁻² | 5,6 × 10⁻³ | 0,15 | 39/41 |

  Fica um pouco acima do Phi-4-mini. A explicação provável, não medida, é a escolha dos experts: um arredondamento pode
  trocar o oitavo pelo nono.
- **Determinismo:** mesmos logits com 1 e 3 threads, lotes de 1 e 7, e nos kernels escalares.

### Desempenho (i7-10610U)

| Mediana de 3 rodadas alternadas (mín. a máx.) | Granite 3.1 1B A400M | Qwen2.5-1.5B |
|---|---:|---:|
| Leitura do texto longo, tok/s | 63,9 (61,6 a 81,2) | 24,3 (24,2 a 32,6) |
| O mesmo texto, em segundos (376 e 301 tokens) | 6,3 (5,0 a 6,6) | 12,9 (9,6 a 12,9) |
| Escrita no chat, tok/s | 23,0 (22,8 a 35,5) | 9,6 (7,9 a 11,5) |
| Pico de memória, MiB | 1467 | 1689 |

Rodada a rodada, o Granite escreveu 2,9 vezes mais rápido (mediana das razões). Ele divide o mesmo texto em 25% mais
tokens, então a vantagem por palavra é menor que a por token.

### Qualidade: perde, e o padrão não muda

As 90 dúvidas congeladas (v1.3), mesmo binário, pela regra fixada em 2026-11-10:

| | Certas | IC 95% | Windows | Debian | Container |
|---|---:|---|---:|---:|---:|
| Granite 3.1 1B A400M | 21/90 | 15,8% a 33,1% | 7/40 | 9/30 | 5/20 |
| Qwen2.5-1.5B | 35/90 | 29,5% a 49,2% | 11/40 | 18/30 | 6/20 |

**O Qwen2.5-1.5B ganha:** acerta 22 que o Granite erra e erra 8 que ele acerta, p = 0,0081.

Um erro pesa mais que a nota: perguntado sobre o que apagar com segurança num disco C cheio (win-001), o Granite sugeriu
`diskpart` com `delete disk`. **Ele não serve para o kit de manutenção.** Serve onde a velocidade importa mais que o
acerto, e como prova de que o caminho de MoE do motor funciona com um modelo real que cabe na RAM.

### De passagem: o prompt padrão num modelo pequeno, e um aviso que faltava

O `fce983a` trocou o prompt padrão do chat por um que manda devolver "apenas o comando". No Qwen 0,5B, com o livro de
comandos ligado, isso quebrou dois testes:
- à pergunta do tempo ligado, ele passou a responder `Get-Date`;
- a "Meu nome é Ana", respondeu com `hostnamectl`, porque a frase casa com a tarefa do nome da máquina.

Os dois prompts foram medidos nos 120 pedidos congelados (`tests/evals/livro-2`): 53 certos com o antigo e 50 com o novo,
3 ganhos e 6 perdas, p = 0,51. A regra escrita antes só trazia o antigo de volta se ele ganhasse. Ela não previa a
conversa comum, que esse conjunto não mede e que os testes do Linux e do macOS mostraram quebrada. Como nos pedidos de
comando os dois empatam, o prompt antigo voltou só para essa combinação: modelo com largura abaixo de 1024 e livro
ligado, no terminal. Os outros modelos, a janela e a web não mudam.

O mesmo CI achou uma falha de segurança: numa máquina Linux em produção, um bloco `powershell` com `Remove-Item` saía sem
aviso, porque o classificador o lia como sh. Agora ele lê também na linguagem que o bloco declara, e vale o risco maior.

## Iteração 18: o modelo lê logs e corrige comandos (2026-12-22)

**Decisão do usuário, que revê a da iteração 8:** o modelo vê a saída do `!comando` e corrige o que falhou, e as falhas
repetidas não enchem a tela.

### Como ficou

- **O que o modelo escreve só roda sozinho fora de produção e dentro de uma lista fechada** de programas que só imprimem
  (`risco_roda_sozinho`), sem `# Decisões: o que caiu e o que sustenta o projeto

Este documento registra a revisão da v0.1 para a v0.2, feita com um critério simples: cada ideia precisa provar,
com medição, que serve ao objetivo **"modelo com alta eficiência, em produção"**. O que não provou foi removido.

Ambiente de medição: Intel i7-10610U (4 núcleos / 8 threads), 32 GB de RAM, Windows 11 e WSL2 (Linux 6.18), GCC 15.1
(MinGW UCRT64) e GCC 13 (Linux), modelo Qwen2.5-0.5B-Instruct Q8 (531 MiB).

## Ideias derrubadas

### 1. Cache LRU próprio de "tiles" sobre `pread`, para "memória limitada"

**Tese original:** ler os pesos sob demanda em blocos de 64 KB, com um cache associativo de 4 vias dentro de um
orçamento de memória.

**Por que caiu:**

- **Os pesos ficavam duas vezes na RAM:** uma no page cache do kernel (que o `pread` preenche) e outra no cache da
  aplicação. O "orçamento" excluía justamente a cópia maior, então a promessa de memória limitada não se cumpria.
- Havia lookup com hash e LRU **para cada pedaço de linha**, e uma chamada `tile_get` **para cada elemento** de norma e
  de viés.
- Com o modelo inteiro cabendo no cache (orçamento de 1 GiB), o decode continuava em 2 tok/s. Portanto o gargalo nunca
  foi o disco.

**Substituto:** `mmap` / `MapViewOfFile`. Leitura sem cópia, uma única cópia na RAM, páginas limpas que o SO pode
descartar sob pressão, e readahead do kernel. O `--memory-mib` passou a ter um significado honesto: o teto do heap (KV,
ativações, tokenizer). Heap medido: 22 MiB em vez de 1024 MiB.

### 2. "AVX2" que soma na ordem escalar

**Tese original:** garantir resultado idêntico entre escalar e AVX2 somando os produtos um a um, na ordem das colunas.

**Por que caiu:** o AVX2 só convertia e multiplicava; a soma continuava sequencial. Era SIMD apenas no nome. Para
manter a identidade bit a bit, o código abria mão de quase todo o ganho do SIMD.

**Substituto:** quantizar as ativações em Q8 (bloco de 32) e fazer o **produto inteiro exato** (`maddubs`/`madd`). A
soma inteira não depende de ordem; a acumulação em float segue uma ordem fixa de 8 lanes, que o escalar reproduz. A
identidade bit a bit continua garantida, agora sem custo de desempenho.

**Custo medido em qualidade:** perplexidade 5,2750 → 5,2774 (**+0,046%**), top-1 idêntico em 96,3% das posições e KL
médio de 0,0015 nats, em 164 tokens de texto em português com teacher forcing contra o motor da v0.1
(`scripts/compare-traces.ts`).

### 3. Uma única thread

Decode é limitado por banda de memória; uma thread não satura o barramento. Agora há um pool com partição estática
de linhas, e o resultado é idêntico com 1 a 256 threads (testado).

### 4. Prefill sequencial, um token por vez

Cada token do prompt relia todos os pesos. Agora o mesmo caminho de código processa lotes (padrão de 32 tokens), e o
kernel `x4` lê cada linha de pesos uma vez para 4 tokens, com 4 acumuladores independentes que escondem a latência de
soma em ponto flutuante. Prefill numa thread: 22 → 43 tok/s; com 4 threads: 67–95 tok/s.

### 5. Recalcular `powf`/`cosf`/`sinf` do RoPE por cabeça, por camada

Eram 24 camadas × 16 cabeças × 32 pares × 3 funções transcendentais por token. Agora a tabela é calculada uma vez
por token (em double) e reaproveitada em todas as camadas e cabeças.

### 6. Validar escalas Q8 a cada acesso

Um `isfinite` por bloco no laço mais quente. Agora todas as escalas e todos os valores F32 são validados **uma vez, na
carga, em paralelo**. A segurança é a mesma (checkpoints corrompidos continuam sendo recusados, e há testes para
isso), sem custo no laço.

### 7. Limite do prompt em bytes igual ao contexto em tokens

Um texto em português de 600 bytes (cerca de 160 tokens) era recusado com contexto de 512 tokens. O limite agora é de
4 bytes por posição de contexto, e a checagem real é feita sobre os tokens.

### 8. Só Linux/POSIX

O código original nem compilava no Windows. Agora existe uma camada de plataforma (`src/platform.c`,
`src/threadpool.c`) para Win32 e POSIX, com argv em UTF-8 no Windows, stdout binário e saída que nunca corta um
caractere UTF-8 no meio (importante em streaming no console).

### 9. Narrativa "inspirado no Kimi K3" e "MoE"

Nenhum modelo MoE treinado roda nesta base; os dois modelos reais são densos. A documentação deixou de vender MoE e
diz exatamente o que existe. O código de roteamento continua, porque é pequeno e coberto por testes sintéticos, mas
**suportar um MoE treinado de verdade** passou a ser item explícito do roadmap. Sem isso, o nome do projeto é uma
promessa e não uma capacidade.

### 10. Higiene do repositório

- Binário Linux pré-compilado sem procedência reproduzível: removido (o CI compila).
- 531 MiB de pesos dentro da árvore de código: movidos para `models/` e ignorados pelo git.
- Logs e JSONs de validação da versão antiga: removidos da árvore (continuam no primeiro commit). Eles descreviam um
  motor que não existe mais.
- Um arquivo C de 800 linhas com vários comandos por linha virou módulos coesos de 100 a 450 linhas.
- Testes em Python (que dependiam de recursos removidos) deram lugar a testes C (kernels, pool) e a uma suíte
  TypeScript/Bun (integração, validação de entradas hostis, goldens do tokenizer, modelos reais).


## Iteração 2: quantização abaixo de 8 bits

Ferramentas novas para decidir com dados: `--perplexity` (NLL com teacher forcing no próprio runtime) e
`smolmoe-quantize --simulate-bits N` (restringe os pesos Q8 a uma grade de N bits sem escrever kernels). Avaliação:
`tests/goldens/eval-pt.txt`, 1038 tokens de português em vários registros (narrativa, notícia, receita, ciência,
diálogo, código). **Limitação:** o texto foi escrito para o teste e é uma amostra única; diferenças abaixo de ~1% estão
dentro do ruído.

### Correção de uma afirmação minha

Na iteração 1 eu escrevi que o decode estava "no teto de banda de memória". Isso só vale para o Q8 com 4 threads neste
notebook (~15 GB/s). Um formato menor desloca o gargalo para a computação, porque o i7-10610U (15 W) baixa o clock com
AVX2 em todos os núcleos. A frase "basta ler menos bytes" estava errada da forma como a escrevi.

### Q4 (bloco 32, escala f16): derrubado

| Variante | Bytes/token | Perplexidade | Δ vs Q8 |
|---|---|---|---|
| Q8 | 556 MB | 11,39 | — |
| Q4 só no FFN | 380 MB | 12,86 | +12,9% |
| Q4 exceto embedding | 355 MB | 13,36 | +17,3% |
| Q4 em tudo | 278 MB | 13,76 | +20,8% |

O critério de aceite era menos de 3%. Num modelo de 0,5B, 4 bits destrói qualidade; a simulação de 4 bits (13,80)
reproduz o Q4 real, o que valida o método de simulação. Os kernels Q4 foram removidos. Um Q4 melhor (escalas por
sub-bloco, estilo K-quant) só volta a ser considerado com modelos de 1,5B ou mais.

### Q5 (bloco 32, escala f16, 22 bytes): mantido como opção de memória, não de velocidade

| | Q8 | Q5 | Q5 com embedding Q8 |
|---|---|---|---|
| Bytes por token | 556 MB | 340 MB (−39%) | 399 MB |
| Perplexidade | 11,39 | 11,58 (+1,7%) | 11,51 (+1,1%) |
| Decode, 1 thread | 15,5 tok/s | 11,9 tok/s | — |
| Decode, 4 threads | 27,3 tok/s | 17–22 tok/s | 19,2 tok/s |
| Decode, 8 threads | 25,5 tok/s | 25,4 tok/s | — |

Microbenchmark do kernel com dados no L1: Q8 1,7–2,2 ns por bloco, Q5 4,6 ns por bloco. O Q5 gasta cerca de 26
micro-ops por bloco (desempacotar 5 bits) contra cerca de 12 do Q8, num núcleo que despacha 4 por ciclo. Duas
otimizações foram medidas:

- Conversão f16 por F16C (instrução exata): decode de 15,7 para 22,1 tok/s. **Ficou.**
- Desempacotamento sem pressão na porta 5 e escalas pré-multiplicadas: nenhum ganho mensurável. Ficou por ser
  equivalente e mais simples de ler.

**Veredito:** neste hardware o Q5 não acelera; ele economiza 39% de RAM e disco por +1,7% de perplexidade. É útil em
máquinas apertadas e decisivo para modelos maiores (um Qwen 1,5B cai de 1,7 GB para 1,05 GB). O padrão continua sendo
Q8. Em máquinas com mais computação por byte de banda (desktops, servidores), o Q5 deve ganhar velocidade, mas isso
**não foi medido**.


## Iteração 3: o modelo é um arquivo, e o arquivo é um programa

### Ideia derrubada: "modelo = três arquivos + flags, sem conversa"

Para usar o Qwen era preciso apontar `--model`, `--config` e `--tokenizer`, montar um `--prompt` e rodar um processo por
pergunta. Qualquer pessoa fora do terminal desistiria antes da primeira resposta.

### O que entrou

| Medida (i7-10610U, Windows) | Três arquivos | `qwen-pt.exe` |
|---|---|---|
| Arquivos necessários | 3 + executável | 1 |
| Tamanho | 556 MB + 4 MB + 200 KB | 560 MB (340 MB com Q5) |
| Partida (`load_seconds`) | 0,19 s | 0,15 s |
| Hash dos logits | referência | idêntico (Windows e Linux, testado) |
| Dependências | — | só DLLs do sistema (KERNEL32, UCRT, SHELL32) |

- **Contêiner v3 com blobs** (`__config__`, `__tokenizer__`). O tokenizer e a config passaram a ser lidos de memória,
  num leitor único que serve tanto arquivo quanto blob.
- **`smolmoe-bundle`**: valida a consistência entre config, tokenizer e pesos construindo o modelo antes de escrever,
  e revalida a saída depois. Ele recusa, por exemplo, uma config com o número de camadas errado.
- **Chat multi-turno** com cache KV reaproveitado. A memória entre turnos foi testada ("Meu nome é Ana", depois "Qual é o
  meu nome?" responde "Ana") e o `/limpar` também ("Ana" some).

### Achados durante a iteração

- **Bug real no Windows em português:** as mensagens de erro do sistema saíam como "n�o", porque `FormatMessageA` usa
  a codepage local. Corrigido para `FormatMessageW` com conversão para UTF-8.
- **Qualidade do modelo, não do runtime:** perguntado sobre a capital do Brasil, o Qwen 0,5B respondeu "São Paulo".
  Um executável fácil de usar torna esses erros mais visíveis, e o README diz para revisar as respostas.
- **Revisão independente do código da iteração:** nada de segurança de memória, overflow ou posição de contexto. Os
  5 achados menores foram corrigidos:
  - Linha longa no console do Windows derrubava o chat; agora é cortada na fronteira de caractere e avisada.
  - Linhas longas viravam vários turnos.
  - Pares surrogate (emojis) partidos entre leituras viravam lixo.
  - Falha ao mapear o próprio executável era fatal.
  - `remove` + `rename` não era atômico no Windows (agora `MoveFileExW`).

  Um teste de regressão novo falha no binário antigo e passa no novo. A leitura via `ReadConsoleW` (console
  interativo do Windows) não é coberta por teste automático, porque um pipe não exercita esse caminho.

## Iteração 4: o modelo chama funções

A pergunta que motivou a iteração: "quanto tempo falta para o Natal?". O modelo não tem relógio e inventava ("10 dias
antes do Natal"). Com a data no prompt de sistema, errava a conta ("2026 − 2026 = 0 dias"). Um modelo de 0,5B não faz
aritmética de datas.

### Ideia derrubada: "o Qwen 0,5B não sabe chamar funções"

Ele sabe. Quem impedia era o runtime, de duas formas:

- O conversor marca todo token extra do Qwen como de controle, inclusive `<tool_call>`, e o sampler banía todos.
- O texto `<tool_call>` no prompt de sistema virava caracteres comuns, e no treino ele é um token só.

Corrigida a codificação, a probabilidade do primeiro token da resposta ser `<tool_call>` subiu da **posição 3183 para
a posição 1**, com p = 0,93 (pergunta em inglês) e 0,73 (em português). O texto do usuário continua codificado como
texto puro, então quem digita `<tool_call>` não injeta uma chamada (há teste para isso).

### Ideia derrubada: "basta o modelo extrair os argumentos"

A primeira versão de `dias_ate` recebia mês e dia como inteiros. O modelo escolhia a ferramenta certa, mas convertia
mal: "Natal" virava 30/11, e "12 de outubro" virava o mês 12. Converter nome de mês em número é raciocínio, e um 0,5B não
faz isso.

O que entrou foi o princípio de que **o modelo decide e copia, e o C calcula**:

- `dias_ate` recebe a data como texto, do jeito que o usuário escreveu. O `calendar.c` entende "25 de dezembro",
  "25/12", "2026-12-25" e feriados, inclusive os móveis (Páscoa, Carnaval, Corpus Christi, Dia das Mães e dos Pais).
- **Aterramento:** se a mensagem do usuário tem uma data, ela vale mais que o argumento do modelo. Um ano passado
  inventado pelo modelo é descartado, e vale a próxima ocorrência.
- **Portão por mensagem:** as ferramentas ficam declaradas no prompt de sistema, mas o sampler só pode produzir
  `<tool_call>` quando a mensagem fala de data ou de tempo ("hoje", "horas", "falta", uma data ou um feriado). Antes do
  portão, o modelo chamava `dias_ate` para "qual é a capital da França?".
- O resultado traz uma frase pronta (`resumo`) como **primeiro** campo. O modelo a copia, e para de escrever
  "49 dias atrás".

### Medição (`bun scripts/eval-tools.ts`)

Cada pergunta roda num chat novo, com o relógio fixo em 2026-11-06 10:30 (uma sexta-feira) e decodificação gulosa,
portanto o resultado é determinístico. Uma resposta só conta como certa com o número exato e sem "atrás"/"passou"
para datas futuras.

**Conjunto de desenvolvimento** (`--set dev`): 12 perguntas sobre datas e 5 de controle. Foi com ele que escolhi o
desenho. Por isso o número dele é otimista:

| Variante | Ferramenta certa | Resposta certa | As duas |
|---|---|---|---|
| A. `dias_ate(mes, dia)` inteiros, sem portão | 15/16 | 10/14 | 12/16 |
| B. data como texto, `calendar.c`, campo `resumo` | 13/16 | 13/14 | 13/16 |
| C. B sem os exemplos na descrição da ferramenta | 14/17 | 12/15 | 12/17 |
| D. B com portão por mensagem e aterramento | 17/17 | 13/15 | 15/17 |
| E. D com o `resumo` como primeiro campo | 17/17 | 14/15 | 16/17 |
| F. E com "Hoje é ..." no início do `resumo` (derrubada) | — | — | sessão: 4/17, era 10/17 |
| **G. E com validação da chamada e resposta nunca vazia (atual)** | **17/17** | **14/15** | **16/17** |

As variantes A e B ainda aceitavam "49 dias atrás" como certo, e a pergunta de carnaval só entrou na C. Por isso os
números de A e B estão otimistas.

**Perguntas novas.** Um revisor apontou o problema certo: medir no mesmo conjunto usado para escolher o desenho é
estudar com a prova. Fiz então dois conjuntos de perguntas novas, cada um escrito antes de rodar:

| Conjunto | Versão | Ferramenta certa | Resposta certa | As duas |
|---|---|---|---|---|
| `holdout`: 17 perguntas, inclusive controles com "hora", "horas" e "feriado" | E | 13/17 | 13/15 | 12/17 |
| `holdout`, depois de corrigir o que ele mostrou (já não é inédito) | G | 16/17 | 13/15 | 15/17 |
| **`holdout2`: 15 perguntas, rodado uma única vez** | **G** | **14/15** | **9/12** | **12/15** |

**O número honesto é o do `holdout2`: 12 de 15 (80%).** As perguntas sobre datas acertam bem mais que as outras: o
número de dias sai exato sempre que a ferramenta é chamada. O que o `holdout` revelou e foi corrigido:

- **Chamadas indevidas.** O portão abre com "horas" ou "feriado", e o modelo chamava `dias_ate` em "Quantas horas tem
  um dia?" ("Um dia tem 24 horas. Para 1 de janeiro de 2027 ... há 56 dias").
  - Correção: o runtime **valida a chamada antes de executar**. `dias_ate` só vale se a mensagem nomeia uma data ou um
    feriado.
  - Se nenhuma chamada da resposta vale, ela é desfeita (o cache KV é sobrescrito a partir do início da resposta), e o
    modelo responde de novo com as ferramentas banidas.
- **Respostas vazias.** Com o `<tool_call>` banido, a segunda escolha do modelo costumava ser o fim do texto. Agora o
  primeiro token de uma resposta nunca pode ser `<|im_end|>`.
- **Encadeamento de chamadas.** Agora há uma rodada de ferramenta por mensagem: depois do resultado, o modelo responde
  sem poder chamar de novo.

O que o `holdout2` mostrou, e fica **sem corrigir** de propósito (corrigir agora exigiria um terceiro conjunto inédito
para medir):

- "Falta muito para o réveillon?" sai com o número certo, mas como "55 dias atrás".
- "Estamos em que ano?" não abre o portão, porque "ano" não está na lista de palavras.
- Em "Quantos dias tem uma semana?", a chamada foi descartada. Na segunda tentativa, sem ferramentas, o modelo
  escreveu o JSON da chamada como texto, e ele aparece para o usuário.
- Dia da semana ("Quantos dias até sexta?") não é suportado por `dias_ate`.
- Perguntas de conhecimento falham com e sem ferramentas: "Dom Casmurro" sai como "José Saramago", e o maior planeta
  sai como "Mercúrio". O modelo tem 0,5B.

**Conversa longa** (`--session`): todas as perguntas numa conversa só. A resposta da pergunta *i* é o trecho de saída
que aparece quando a conversa passa de *i−1* para *i* perguntas. O script confere essa propriedade de prefixo, então ela
também testa o determinismo.

- Nas versões E e G, a escolha de ferramenta foi 11/17 e a resposta, 10/15. A validação não muda a conversa longa.
- No meio da conversa, o modelo deixa de chamar `data_atual` e inventa a hora ("14h") e o mês ("outubro").
- Esse continua sendo o ponto mais fraco. `/limpar` volta ao comportamento de chat novo.

### Custo

As declarações levam o prompt de sistema de 31 para 279 tokens. **Abrir o chat passou de 0,6 s para 5,9 s** neste
notebook (mediana de 3). Elas ficam ligadas por padrão no chat, e `--no-tools` desliga. Num contexto pequeno demais
(as declarações passariam de metade dele), o chat as desliga sozinho e avisa. O próximo passo para esconder esse custo
está no roadmap.

### Escopo honesto

- Só há ferramentas embutidas (`data_atual` e `dias_ate`), e só no chat interativo.
- Ferramentas definidas pelo usuário e o modo `--chat --prompt` com ferramentas ficam para o servidor compatível com
  OpenAI, que tem o campo `tools` e o contrato certo para isso.

## Iteração 5: esteira de desempenho e o trabalho fora das matrizes

Desempenho virou a prioridade. Antes de otimizar, o projeto ganhou como medir.

### A esteira

- `--profile`: o tempo de cada passada dividido por fase (normalização, QKV, atenção, FFN, ativação etc.), nas
  estatísticas JSON. Não muda nenhum bit do resultado (testado).
- `scripts/bench.ts`: cenários fixos ("leitura", com 301 tokens de entrada, e "chat", com 88 de entrada e 64 gerados),
  medianas, tempo por fase e comparação com uma base. Sai com erro se uma métrica piorar além do limiar.
- **Duas armadilhas de medição encontradas e corrigidas:**
  - O `--hash-logits` calcula as 151 mil pontuações do vocabulário para todo token do prompt (18,6% do tempo). O chat
    nunca faz isso, então ele saiu do benchmark. A igualdade entre rodadas é conferida pelo texto gerado.
  - O calor do notebook mudou a escrita de 21,5 para 15,5 tok/s com o mesmo código. Comparar com uma base medida em
    outro momento não é confiável aqui. O modo `--ab BINARIO_ANTIGO` roda os dois binários alternados na mesma sessão.

### O diagnóstico

Prefill de 388 tokens, 4 threads, antes da mudança:

| Fase | 1 thread | 4 threads |
|---|---|---|
| FFN (gate/up/down) | 66,7% | 56,1% |
| Atenção | 14,2% | 13,5% |
| Quantização + ativação + normalização | 9,2% | **21,3%** |
| QKV + saída da atenção | 9,7% | 8,8% |

A quantização, a ativação (SiLU com `expf`) e a normalização rodavam numa thread só e **não encolheram com 4 threads**.
Com 1, 2, 4 e 8 threads, o prefill ia a 30,8, 47,3, 54,8 e 62,4 tok/s.

### A mudança

- **Exponencial própria**, idêntica bit a bit no caminho escalar e no AVX2. Usa uma tabela de 32 valores de 2^(j/32)
  (gerada com aritmética inteira exata em `scripts/gen-exp-table.ts`) e um polinômio de grau 4, tudo em double, com um
  único arredondamento para float.
- **SiLU e quantização em AVX2**, idênticas bit a bit às versões escalares, inclusive em infinitos, NaN e todos os
  tamanhos de cauda.
- **Trabalho por token dividido entre as threads**, com a linha de cada token inteira numa thread só. Por isso o
  resultado não depende do número de threads.

### Ideias derrubadas

- **Exponencial em float (polinômio do Cephes):** errava 1 ulp em 10% das entradas, contra 0,01% do `expf` do sistema.
  Isso já bastou para mudar uma resposta do modelo (abaixo). A versão em double acerta o arredondamento em mais de
  99,99% e ficou.
- **"A mudança de exponencial é a única mudança numérica":** isso era uma hipótese até ser testada. O código novo
  compilado com o `expf` do sistema dá logits **idênticos bit a bit** aos do binário antigo em todas as 63 posições do
  teste. Vetorizar e paralelizar a quantização, a ativação e a normalização não mudou nenhum bit.

### Um efeito que a medição revelou

O teste de histórico do chat passou a falhar: "Meu nome é Ana e eu moro em Recife." virou "Meu nome é Renato…" na
resposta do modelo. O rastreamento dos logits mostrou o mecanismo:

- As posições 0 a 33 continuaram idênticas bit a bit.
- Nas posições 34 a 38 houve diferenças de 10⁻⁵ (uma exponencial 1 ulp diferente).
- Na posição 39, a diferença saltou para 0,39. Um valor que caía na fronteira de arredondamento de 8 bits mudou de
  degrau, e isso se propagou pelas 24 camadas.
- Na posição 55, a versão antiga escolhia entre dois tokens com margem de **0,02**, e a escolha virou.

O teste verifica o histórico do runtime, não a sorte do modelo. A mensagem passou a ser "Meu nome é Ana.", que as duas
versões respondem igual e com folga. **Lição:** um modelo que quantiza as ativações amplifica diferenças mínimas, e a
saída gulosa em empates próximos não é estável sob nenhuma mudança numérica.

### Resultado

| | Antes | Depois | Variação |
|---|---|---|---|
| Leitura (301 tokens), tok/s | 45,1 / 44,4 | 57,6 / 53,9 | **+27,6% / +21,5%** |
| Leitura do chat (88 tokens), tok/s | 47,9 / 51,0 | 66,7 / 67,5 | **+39,3% / +32,2%** |
| Tempo até o 1º token no chat | 2,08 / 1,96 s | 1,54 / 1,51 s | **−26% / −23%** |
| Escrita, tok/s | 19,1 / 16,8 | 21,4 / 16,5 | +11,7% / −2,1% (não confirmado) |
| Perplexidade (1038 tokens) | 11,3885 | 11,3681 | −0,18% (ruído) |
| Datas: desenvolvimento / perguntas novas | 16/17 · 12/15 | 16/17 · 13/15 | igual (1 resposta virou) |

Duas sessões A/B, 5 rodadas cada. A fase "fora das matrizes" caiu de 23% para cerca de 3% do prefill. Agora o prefill
é 70% produto de matrizes e 13% atenção: são os próximos alvos.

**Ganho colateral:** sem `expf` da libm no caminho do modelo, Windows e Linux passam a produzir os mesmos números,
exceto pelas tabelas de RoPE, que ainda usam `cos`/`sin` em double.

### Determinismo bit a bit: continua

Com desempenho como prioridade, revimos a regra que exige resultado idêntico com qualquer número de threads, lote e
kernel. Ela continua:

- Tudo o que o diagnóstico apontou foi resolvido sem quebrá-la.
- Até a instrução de multiplicar e somar (FMA) cabe nela, porque o `fmaf` do C dá o mesmo resultado.
- É ela que torna a esteira barata: se o hash dos logits não mudou, a otimização não mudou nenhum número e a qualidade
  não precisa ser medida de novo.

**Critério de exceção:** se uma medição mostrar que a regra bloqueia um ganho acima de 15%, a regra cai de propósito e
o efeito na qualidade é medido (perplexidade e conjuntos de perguntas) antes de aceitar.

## Iteração 6: Phi-4-mini, o primeiro modelo fora da família Qwen

**Pedido:** suporte a Gemma e Phi. **Decisões do usuário:** começar pelo Phi-4-mini, validar sem referência externa
(nem Python, nem llama.cpp) e obter o Gemma pelo aceite dos termos no Hugging Face (pendente).

### O que o motor ganhou

- **Rotação parcial e fator do RoPE**, como chaves opcionais da config (`rotary_dim`, `rope_attention_factor`). O
  Phi-4-mini roda 96 das 128 dimensões de cada cabeça e multiplica cos/sin por √(17/12) ≈ 1,19024. Sem as chaves, o
  resultado é idêntico bit a bit ao anterior (testado).
- **Tokenizer do GPT-4o (`o200k`)** e **template de chat do Phi**, com o formato `.qbp` v2. O v1 continua valendo: as
  11 referências do Qwen e um corpus adversarial de 403 casos ficaram idênticos.
- **Tabela de classes Unicode no 16.0**, a mesma versão do motor de regex que o Hugging Face usa. O gerador foi
  portado para TypeScript, com os arquivos da Unicode fixados por SHA-256.
- **Orçamento de memória padrão** = 512 MiB + o cache de atenção de até 2048 posições. Com 2048 posições, o cache
  do Phi sozinho ocupa 512 MiB; antes era preciso passar `--memory-mib` à mão. O teto de 2048 vem da revisão: sem
  ele, um `--context` enorme pediria dezenas de GB sem a mensagem que orienta o usuário.
- **Conversor em TypeScript** (`scripts/convert.ts`) no lugar do Python. Ele reproduz os 5 arquivos do Qwen **byte a
  byte** (inclusive os hashes do Release) e converte o Phi em cerca de 40 s.

### Como validamos sem referência externa

1. **Especificação a partir do código oficial.** Toda fórmula foi citada com arquivo e linha do `modeling_phi3.py` e
   do `modeling_rope_utils.py`.
2. **Implementação de referência independente**, em TypeScript e em double. Ela lê os pesos bf16 originais e segue a
   semântica do Hugging Face (meia rotação, pesos fundidos, IDs originais). Não usa nada do conversor nem do runtime,
   e tem 57 testes com valores calculados à mão. Para "Qual é a capital do Brasil?", ela continua com "A capital do
   Brasil é Brasília." Um erro sutil de implementação dificilmente produziria português correto.
3. **Tokenizer:** 42 casos comparados com o `js-tiktoken` (`o200k_base`), mais 300 mil textos aleatórios na regra de
   divisão. Dois agentes escreveram, cada um por conta própria, o gerador do `.qbp` do Phi, e os arquivos saíram
   idênticos byte a byte.
4. **Motor contra a referência, posição por posição:**

| Texto | Mesma escolha (top-1) | KL típica | Onde diverge |
|---|---|---|---|
| Chat de 18 tokens | 18/18 | 10⁻³ a 10⁻² | — |
| Português corrido, 67 tokens | 64/67 | 10⁻³ a 5×10⁻³ | 3 quase empates na referência (margens 0,006, 0,034, 0,087) |

A diferença **não cresce com a posição**; um erro de RoPE cresceria. O maior desvio fica na posição 0 (KL 0,08 a
0,2), onde a rotação é a identidade e a atenção vê um único token. A hipótese, não medida, é o arredondamento para
8 bits das ativações grandes do primeiro token.

### Resultado

| | Qwen2.5-0.5B | Phi-4-mini (3,8B) |
|---|---|---|
| Bits por byte no texto em português (menor é melhor) | 0,985 | **0,818** (−17%) |
| Escrita / leitura neste notebook | ~17–21 / ~55 tok/s | ~3,9 / ~12 tok/s |
| Memória | 0,55 GB | 4,4 GB |
| 15% de 230; desconto de 25% em 80; 10 milhas em km | "030", 50, 1,61 | **34,5, 60, 16,093** |
| Comando PowerShell para renomear um arquivo | nome errado | **certo** |

A perplexidade bruta (11,4 contra 12,0) não serve para comparar: o Phi divide o mesmo texto em 843 tokens, e o Qwen
em 1038.

### O que ficou de fora

- **Ferramentas no chat do Phi:** as fontes divergem sobre o formato de chamada de função. O chat do Phi roda sem
  ferramentas até que isso seja testado no próprio modelo.
- **Contexto acima de 4096:** exigiria os fatores longos do "longrope", que mudam a partir da posição 4096. O
  conversor declara `max_context=4096`.
- **Release:** 4,3 GB passa do limite de 2 GB por arquivo do GitHub, então o Phi é obtido pela conversão.
- **Gemma:** aguarda o aceite dos termos. Exige mais peças no motor (GELU, 4 normalizações por camada, normalização
  de Q/K, atenção local de 512 tokens, duas frequências de RoPE, cabeça de tamanho próprio) e um tokenizer
  SentencePiece de 262 mil peças.

## Iteração 7: a calculadora não passou no teste às cegas, e entrou por decisão do usuário

**Pedido:** ferramentas novas, começando por `calcular`. Motivo: na iteração 6, o Qwen 0,5B respondeu "030" para
"15% de 230" e 50 para um desconto de 25% em 80.

### O que foi construído

- **Avaliador de expressões em C**, em double. Entende símbolos e palavras ("mais", "vezes", "15% de 230"), número no
  formato brasileiro, e devolve o resultado formatado do mesmo jeito ("1.126,83").
- **Aterramento:** todo número da conta tem que vir da mensagem, em algarismos ou por extenso. As exceções são
  constantes pequenas e porcentagens.
- **Chamada forçada:** quando a mensagem é só uma conta e o modelo escolhe outra ferramenta, o runtime abre a chamada
  de `calcular` e o modelo escreve só a expressão.
- Testes de unidade e correções da revisão de código.

### Como medimos

- **Conjunto às cegas:** 55 perguntas (40 contas em 20 categorias e 15 controles que têm números mas não pedem
  conta). Foram escritas por um agente sem acesso ao código e commitadas antes da ferramenta ficar pronta (`f41d518`).
  O conjunto rodou uma única vez.
- **Linha de base:** o mesmo modelo, com as mesmas perguntas, sem ferramentas. A comparação é pergunta a pergunta.
- **Leitura dos números só no formato brasileiro.** Na primeira contagem, o avaliador também aceitava a leitura
  americana ("1,776" como 1776), o que inflava o placar. A recontagem usou as respostas gravadas, sem rodar o modelo
  de novo, e mudou um acerto em cada lado.

### Resultado

| | Sem ferramentas | Com `calcular` |
|---|---|---|
| Resposta certa (40 contas) | 11 (IC 95% 16–43%) | 12 (IC 95% 18–45%) |
| Chamadas indevidas (15 controles) | 0 | 2 |

Pergunta a pergunta: 4 certas nos dois casos, **8 que só a ferramenta acertou e 7 que ela fez errar**. Na prática, a
ferramenta troca um erro por outro.

- **O que ela resolveu:** conta direta e porcentagem simples. Exemplos: "sete vezes oito", "48 x 25 + 17*3 − 90/6",
  reajuste de 4,5%, juros compostos e preço por quilo.
- **O que ela piorou:** o modelo escreveu a fórmula errada, e a conta exata de uma fórmula errada continua errada:
  - troco como "67,35 − 100" (R$ −32,65);
  - o total no lugar da gorjeta;
  - porcentagem de acerto como 40 ÷ 34;
  - "(125 + 375) ÷ 4 × 3 − 18" sem os parênteses (388,25 no lugar de 357);
  - regra de três inversa (pedreiros) como 15 ÷ 4.
- Em 13 das 40 contas o modelo nem chamou a ferramenta. Em 3 delas, que ele acertava sozinho, errou mesmo sem
  chamar: as declarações no prompt de sistema já mudam a resposta.
- Chamadas indevidas: "2 + 2 = 5", na pergunta sobre o livro *1984*, abriu a calculadora. "desde segunda" abriu
  `data_atual` (o portão de datas já tinha essa falha).
- O avaliador foi conferido à parte nas expressões das falhas e calcula certo. **O gargalo é o modelo montar a conta.**

### Ideia derrubada: "o modelo decide e copia, e o C calcula" também vale para contas

Nas datas funcionou porque o argumento é copiado da mensagem ("natal"). Numa conta, o argumento é a fórmula, e
escrever a fórmula é justamente o raciocínio que um modelo de 0,5B não faz. Forçar a chamada sempre não foi testado,
e o ganho esperado é pequeno pelo mesmo motivo: a fórmula continuaria sendo do modelo.

### Decisão

- A recomendação técnica era deixar `calcular` fora do `main`. **O usuário decidiu incluí-la**, e ela vem ligada por
  padrão, junto com `data_atual` e `dias_ate`. O resultado às cegas continua valendo: com o Qwen 0,5B ela não melhora
  o placar e faz errar contas que o modelo acertava sozinho. `--no-tools` desliga todas as ferramentas.
- **Ver a conta que o modelo escreveu:** o aviso `[ferramenta] calcular: ...` (no stderr) mostra a expressão e o
  resultado. É por ele que se separa erro de fórmula de erro de conta.
- **Custo:** a declaração da `calcular` soma 118 tokens ao prompt de sistema, que vai a 397. Abrir o chat leva cerca
  de 5,9 s com as ferramentas e 0,4 s com `--no-tools` (mediana de 3, alternadas).
- **Reavaliar com um modelo que escreve fórmulas melhor.** Sem ferramenta, o Phi-4-mini já acertou "15% de 230" e o
  desconto (iteração 6). A v0.5.0 passou a oferecer as ferramentas ao Phi sem testá-las nele. Em 2026-12-20, testado à
  mão, ele chamava uma ferramenta para toda mensagem: respondia "Olá" com `"data_atual"`, repetia a chamada em vez
  de responder e usava `contar` para "Qual a capital do Brasil?". O Phi voltou a conversar sem ferramentas. O
  protocolo para religá-las continua sendo usar um conjunto novo às cegas e comparar pergunta a pergunta.
- **Prompt de sistema do Phi:** sem ferramentas, o Phi leu a regra de devolver só o comando como uma ordem para
  toda mensagem: respondeu "Olá" com `print("Olá")` e "Tudo bem?" com `df -h`. Ele tem o próprio prompt
  (`CHAT_PHI_SYSTEM`), que diz primeiro que ele conversa e só depois que comando é só para pedido explícito. Com ele,
  cumprimenta, responde "Brasília" e devolve o comando do PowerShell, mas com uma explicação depois. O prompt dos
  outros modelos não mudou, para não mexer no Qwen 0,5B já ajustado nem nos prompts processados já publicados para a
  web.
- **Lição de processo:** a maquinaria toda (aterramento, chamada forçada, revisão) foi construída antes de testar a
  hipótese central às cegas. No ajudante de comandos, primeiro se mede às cegas o modelo com os exemplos recuperados,
  contra o modelo sem eles. A maquinaria de segurança só é construída se esse ganho aparecer.

## Iteração 8: `!comando` no chat

**Pedido:** uma linha que começa com `!` roda no shell em que o chat está, e só quando o usuário digita. **Decisões do
usuário:** a saída fica só na tela (o modelo não a vê; **revista na iteração 18**) e o perfil do PowerShell não é
carregado.

### O que a implementação ensinou

- **Qual shell:** o processo que abriu o chat (`pwsh.exe`, `powershell.exe`, `cmd.exe`, `bash.exe`). Com duplo
  clique quem abre é o Explorer, e vale o shell do sistema. O caminho completo do processo pai distingue o bash do
  Git do bash da WSL. Um nome passado em `--shell` é procurado só nas pastas do PATH, nunca na pasta atual.
- **Cada shell recebe a linha de um jeito:**
  - cmd: `/d /s /c "linha"`, que ele lê como se tivesse sido digitada;
  - PowerShell: `-Command` com as aspas do `CommandLineToArgvW`. A primeira versão usava `-EncodedCommand`, que
    dispensa aspas, mas o Windows PowerShell 5.1 escreve os erros em XML (`#< CLIXML`) sempre que a saída é
    redirecionada. Medido: com `-Command` os códigos de saída são os mesmos do terminal (1 quando o último comando
    falha);
  - bash no Windows: o comando vai numa variável de ambiente, e a linha é constante
    (`-c "eval \"$SMOLMOE_SHELL_COMMAND\""`). O runtime do MSYS separa argumentos com regras próprias para barras
    antes de aspas, então nenhuma regra de aspas serviria às duas pontas. A variável também entra no `WSLENV`, para o
    bash da WSL vê-la.
- **Texto colado.** Um aviso apontou o risco de "pastejacking": colar um texto com uma linha escondida começando com
  `!` a rodaria. O texto colado vira **uma** mensagem para o modelo, e nada dele roda. Isso também corrigiu um defeito
  antigo: um parágrafo colado virava várias perguntas. A colagem é reconhecida de três jeitos:
  1. **Marcas do terminal** (bracketed paste) no Linux, macOS e Termux. O chat pede ao terminal que envolva cada
     colagem em `ESC[200~ ... ESC[201~` e desliga o eco de caracteres de controle, para as marcas não aparecerem.
     Isso reconhece até uma linha só, colada com o Enter. O terminal volta ao normal na saída, no Ctrl+C e enquanto
     um comando roda.
  2. **Tempo:** depois de ler uma linha, o chat espera 100 ms. Se chegar mais texto nesse intervalo, foi colagem.
  3. **Texto que já esperava quando o prompt apareceu**, que não foi digitado em resposta a ele. A revisão de código
     mostrou o furo que isso fecha: uma colagem grande, numa conexão lenta, chega em pedaços, e uma lacuna maior que
     a janela de tempo faria a linha seguinte parecer digitada. O pedaço seguinte chega enquanto o modelo responde ao
     primeiro.
  - **Testado num console de verdade** com um injetor de teclas (`tests/support/console_input.c`), e num pty Linux
    com o `script`. A linha digitada roda. Não rodam: um bloco colado com o `!` na primeira linha, um `!` escondido
    no meio, uma colagem em dois pedaços e, no Linux, uma linha só colada com as marcas.
  - **Limite honesto, no console do Windows** (e, para as ferramentas, também na janela e no navegador)**:** o
    console não tem as marcas na leitura por linha, então colar uma única
    linha que já termina com Enter é indistinguível de digitá-la, como seria colá-la direto no PowerShell. O mesmo
    vale para as ferramentas: texto colado não força ferramenta (um fuso `+03:00` não é conta, uma data do Event Log
    não é pergunta de dias), mas uma linha de log colada sozinha nesse console ainda pode forçar `calcular` ou
    `dias_ate`. Colada junto com a pergunta, em duas linhas, não força. Ler as marcas exigiria trocar o modo de
    entrada do console (`ENABLE_VIRTUAL_TERMINAL_INPUT`, que o console clássico não marca) ou ler tecla a tecla.
    A janela e a página no navegador também não reconhecem uma colagem; nelas, só uma mensagem de mais de uma
    linha deixa de forçar ferramenta.
  - **Efeito colateral:** o que se digita antes de o chat ficar pronto, ou enquanto ele responde, também conta como
    colado. Na dúvida, o chat não executa, avisa, e o comando é digitado de novo.
- **O console volta como estava.** Um comando pode mudar o modo do console ou a página de código (`chcp 850`) e não
  restaurá-los; o chat salva e restaura os dois a cada `!`. O caminho do `--stats` é aberto antes da conversa, para
  um `!cd` não mudar onde o arquivo é gravado.

## Iteração 9: NEON no ARM64

**Motivo:** a v0.3.0 levou binários para Linux ARM64, Termux e Apple Silicon, mas lá rodava só o código escalar. O
plano combinado era o Release primeiro e o NEON logo depois.

### Como ficou idêntico ao escalar

O contrato de determinismo vale também aqui: os resultados têm de ser os mesmos bit a bit.

- **Produto escalar Q8/Q5:** no escalar e no AVX2, cada uma das 8 lanes acumula a soma exata de 4 produtos
  consecutivos (lane *l* = produtos 4*l* a 4*l*+3). No NEON, os produtos de 16 bits (`vmull_s8`) somados aos pares duas
  vezes (`vpaddlq_s16`, `vpaddq_s32`) dão as mesmas somas inteiras, nas mesmas lanes. Depois vêm as mesmas duas
  roundings por bloco (`d × soma`, depois `+`, sem multiplicação fundida) e a mesma ordem de redução.
- **Quantização das ativações:** `vcvtnq` arredonda como o `lrintf`, e |x × inv| nunca passa de 127.
- **Exponencial da SwiGLU:** as mesmas operações em binary64. Sem gather no NEON, a tabela é lida por lane.
- O NEON faz parte de todo AArch64, então não há verificação em tempo de execução.

### Medição (CI, Apple M2 Pro virtual, 5 threads, A/B alternado contra o binário escalar)

| | Escalar | NEON | Ganho |
|---|---|---|---|
| Leitura de um prompt de 301 tokens | 53,8 tok/s | 141,7 tok/s | 2,6× |
| Leitura no chat | 50,0 tok/s | 148,4 tok/s | 3,0× |
| Escrita no chat | 17,3 tok/s | 64,3 tok/s | 3,7× |
| Primeiro token, prompt longo | 5,63 s | 2,16 s | −62% |

- **Identidade conferida no próprio Apple Silicon:** os testes de kernel comparam escalar e NEON bit a bit, e o hash
  dos logits brutos é o mesmo com NEON, com `--scalar` e com o binário escalar.
- **Cobertura no CI:** os testes de kernel deixaram de chamar o AVX2 pelo nome e comparam o escalar com o backend que
  a máquina escolhe. O CI passou a baixar os pesos também no Windows e no macOS, então os testes com o modelo real
  rodam nos três sistemas. No Windows, isso inclui os de colagem no console.
- **O que não foi medido:** um celular de verdade (Termux). O próximo ganho provável é a instrução `SDOT`, que faz
  num passo a soma de 4 produtos de cada lane.

## Iteração 10: WebAssembly no navegador

**Motivo:** o terceiro item da ordem combinada (Release, NEON, WebAssembly, ImGui). O modelo roda no navegador de quem
acessa, e a hospedagem só entrega arquivos. Guia em [WEB.md](WEB.md).

### Ideia derrubada: Emscripten

O plano previa o Emscripten, mas instalar o emsdk nesta máquina foi bloqueado. O zig 0.13 já estava instalado: ele
compila C para WASI e traz a libc, só que sem pthreads.
- **O pool não precisa de pthreads.** O host cria instâncias do módulo na mesma memória compartilhada antes do
  `main`. Cada uma acerta a própria pilha (`sm_worker_stack`), ocupa uma vaga e dorme em `memory.atomic.wait`. A única
  parte do pool que muda por plataforma passou a ser dormir, acordar, iniciar e esperar workers.
- **O módulo testado é o que o navegador roda,** feito pelo mesmo compilador, sem o JavaScript gerado do Emscripten
  (~100 KB). A página inteira tem 254 KB.
- **Custo:** um host próprio em TypeScript, o `web/wasm-host.ts`, com testes.

### O motor saiu do terminal

A lógica de uma conversa (captura e rollback de chamadas de ferramenta, escolha forçada, reinício por contexto cheio)
estava misturada com stdin e stderr no `chat.c`. Ela foi para o `engine.c`, que escreve num sink de três funções
(texto, fim da resposta, aviso). O terminal, o navegador e a futura interface ImGui usam o mesmo motor.
- **Prova de que nada mudou:** o binário antigo e o novo dão o mesmo stdout e os mesmos avisos, byte a byte, em
  roteiros que passam pelas três ferramentas, por chamada descartada, chamada refeita, contexto cheio e mensagem longa
  demais.

### Kernels SIMD128, idênticos ao escalar

Eles seguem a estrutura do NEON:
- **Produtos:** produtos exatos de 16 bits (`i32x4.dot_i16x8`), com as somas de 4 em 4 feitas por embaralhamento, o
  que dá a mesma lane *l* = produtos 4*l* a 4*l*+3.
- **Contas em float:** multiplicação e soma separadas.
- **Quantização:** arredonda para o par mais próximo (`nearest`).
- **Recorte do `exp`:** usa `pmin`/`pmax`, que têm exatamente a semântica `x < LO ? LO : x` do escalar.

O "relaxed SIMD" fica de fora.

**Conferido:**
- os testes de kernel passam dentro do wasm com `SM_EXPECT_SIMD=1`;
- o hash dos logits do WebAssembly é o do nativo no TinyStories, no Qwen Q8 e no Qwen Q5, com SIMD128, com
  `--scalar` e com 1, 2 e 4 threads;
- um chat com ferramenta sai idêntico ao nativo, tanto pelo executor WASI quanto pelo host da própria página.

O nativo de comparação é o Windows (MinGW) na máquina local e o Linux (glibc) no CI. O wasm usa a libm do musl. Assim,
o `cos`/`sin` das tabelas de RoPE dá os mesmos floats nas três libms, ao menos nesses modelos.

### Medição (i7-10610U)

| Qwen 0.5B Q8 | Escrita | Leitura do prompt |
|---|---|---|
| Nativo, AVX2, 4 threads | 27 tok/s | 60 tok/s |
| Chrome, SIMD128, 4 threads | 11 tok/s | ~18 tok/s |
| bun, SIMD128, 1 thread | 6,8 tok/s | 8,7 tok/s |
| bun, escalar, 1 thread | 1,6 tok/s | 1,7 tok/s |

- **Q8 ou Q5:** o Q8 escreve 1,6× mais rápido que o Q5 no wasm (6,3 contra 4,0 tok/s numa thread). A página fica com
  o Q8; os 220 MB a mais só pesam no primeiro download, que vai para o cache do navegador.
- **Pontos fracos medidos:**
  - a leitura do prompt é 3,3× mais lenta que a nativa;
  - 4 threads rendem só 1,6×;
  - abrir a página custa ~20 s, porque o prompt do sistema com as ferramentas (~400 tokens) é reprocessado a cada
    carga.

## Iteração 11: a janela (Dear ImGui)

**Motivo:** o quarto item da ordem combinada (Release, NEON, WebAssembly, ImGui). O pedido foi uma interface simples
para desktop, e o Windows é obrigatório. Guia em [DESKTOP.md](DESKTOP.md).

### O que foi construído

- **Interface:** Dear ImGui 1.91.9b, copiado sem mudanças para `third_party/imgui`, com o SHA-256 do pacote em
  THIRD_PARTY.md.
  - A 1.92 ficou de fora porque trocou o sistema de fontes.
  - **Windows:** Win32 + Direct3D 11, que não pedem nada além do sistema.
  - **Linux e macOS:** GLFW + OpenGL 3.
- **Sem misturar com o runtime:** o runtime continua C99. A janela é um programa C++17 à parte (`gui/`), que fala
  com o modelo por um cabeçalho C mínimo, `src/desktop.h`.
  - O `desktop.h` só puxa o `engine_sink.h`, que depende apenas de `stdint.h`.
  - O `desktop.c` abre o modelo nos três formatos: `.smoe` autocontido, pasta com `config.ini` ou modelo
    embutido no executável.
- **O motor numa thread de trabalho:** o motor é síncrono, e um `engine_send` leva segundos.
  - A thread é dona do motor e atende a uma fila de pedidos.
  - O sink acrescenta o texto à conversa sob um mutex e acorda a janela.
- **Release do Windows:** `smolmoe-gui-windows-x64.exe` (1,45 MB, estático, só DLLs do Windows) e
  `qwen-pt-gui-windows-x64.exe` (janela + Qwen, 562 MB).

### Ideias derrubadas

- **"Parar" só na interface:** a janela deixaria de mostrar a resposta, mas o modelo continuaria até 512 tokens
  gastando CPU, e o histórico guardaria um texto que o usuário não viu. O "parar" foi para o motor:
  - o `sink.stop` é consultado antes de cada token;
  - parado no texto, o que saiu fica no histórico;
  - parado dentro de uma chamada de ferramenta, o cache KV volta ao início da mensagem, pela mesma regra do rollback de
    chamadas: o histórico nunca guarda uma chamada sem resultado.
  - **Prova:** com o Qwen, depois de uma chamada interrompida, a mesma pergunta recebe exatamente a resposta de uma
    conversa nova.
- **`setjmp`/`longjmp` para sobreviver ao `die()`:** o `die()` também roda nas threads do pool (a validação
  dos pesos é paralela), e um `longjmp` na thread errada corromperia o processo. Ficou assim:
  - os erros esperados (arquivo que não existe, que não é modelo, sem configuração, sem chat) voltam como mensagem de
    `desktop_open`, e dá para escolher outro arquivo;
  - o resto passa por um gancho no `die()` (`die_set_handler`), que estaciona a thread e mostra o erro na janela.
- **Embutir uma fonte (Noto Sans):** seria mais um arquivo externo, de centenas de KB. As fontes do sistema (Segoe UI,
  DejaVu Sans, Arial) cobrem o português, e a fonte do próprio ImGui, que cobre o Latin-1, fica de reserva.

### O que o teste à mão achou

O teste foi no Windows 11, com mensagens do Windows enviadas por script. A tela estava bloqueada, então as capturas
vieram de um gancho próprio: `SMOLMOE_GUI_SCREENSHOT`, em que o F12 lê o quadro direto do Direct3D.
- **Erro na linha de comando travava o processo.** Num programa GUI, `GetStdHandle` devolve NULL mesmo com o stderr
  redirecionado, então a caixa de diálogo de erro abria, invisível, e o processo não terminava. A verificação passou
  para o descritor da biblioteca C, o mesmo que escreveu a mensagem.
- **O Esc apagava o rascunho.** No ImGui, o Esc num campo de texto desfaz a edição, então quem digitava a próxima
  mensagem e apertava Esc para parar a resposta perdia o texto. Agora o Esc tem rota acima do campo e só para a
  resposta.

### Compilar no PowerShell, sem outro gerenciador

O pedido foi suporte ao `make` ou um CMake para o PowerShell, e meios simples de compilar o terminal e a janela, com
um atalho por modelo. O usuário preferiu não trazer outro gerenciador. O CMake também duplicaria o Makefile, que já
cuida dos testes, do WebAssembly, da página e do release.

O `make` não funcionava no PowerShell por três causas, achadas uma a uma:
- **Sem shell POSIX.** O `make` nativo do Windows (o do winget e o `mingw32-make`) cai no `cmd.exe` quando o PATH
  não tem um `sh`, e as receitas usam `mkdir -p`, `test` e redirecionamentos. O Makefile agora usa o `sh` que vem
  com o compilador (`<msys2>/usr/bin`, ou a própria pasta no w64devkit) e põe essa pasta no PATH do build.
- **DLL de mesmo nome antes no PATH.** No PowerShell desta máquina, a pasta do gcc era a 51ª do PATH, e até um `cc`
  direto falhava sem mensagem. O `cc1` carregava uma DLL de outra pasta. O Makefile põe a pasta do compilador na
  frente durante o build.
- **A janela de desenvolvimento não abria (0xC0000139),** pelo mesmo motivo: um `libstdc++` mais antigo no PATH. No
  Windows, a janela agora é sempre ligada estática; o programa de terminal não usa C++.

E um detalhe: o `make` nativo repassa os comandos ao shell pela página de código ANSI e estraga os acentos. Por isso
o `make help` imprime pelo próprio make (`$(info)`), que mantém o UTF-8.

**Conferido no PowerShell e no cmd, numa pasta nova:**
- `make all gui`, em 38 s;
- `make test-unit`;
- os atalhos `qwen`, `qwen-gui`, `qwen-q5` e `stories`: o Qwen Q8 e o Q5 respondem "12" a "7 mais 5";
- a mensagem do `phi` sem os pesos;
- o `all-models` com e sem o Phi.

O Git Bash e o CI (shell do MSYS2) seguem como antes.

### Medição (i7-10610U, Qwen 0.5B Q8, 4 threads)

| | Escrita |
|---|---|
| Janela | 20,9 a 25,2 tok/s |
| Terminal | 23 a 27 tok/s |

- **Abertura:** cerca de 8 s até o chat ficar pronto, quase todos no prompt do sistema com as ferramentas, como no
  terminal.
- **Em repouso:** sem nada acontecendo, a janela dorme até chegar um evento, ou por até meio segundo (o cursor do campo pisca). Durante uma
  resposta, redesenha a cada quadro.

## Iteração 12: comandos prontos em vez de gerados

**Problema:** pedido "capacidade do disco" no chat com o Gemma 3 1B, executado com `!`. O comando rodava sem erro,
mas a coluna de capacidade vinha vazia.

**Reprodução (Gemma 3 1B Q8, greedy, prompt padrão com ferramentas):** quatro pedidos de disco, quatro respostas
erradas. O pior caso foi `Get-PSDrive -Name C | Select-Object Name, Root, Size, FreeSpace`: `Size` e `FreeSpace` são
do `Win32_LogicalDisk`, e o `Select-Object` imprime uma coluna vazia para propriedade inexistente, com código de saída
0. Os outros: `Get-Disk` (disco físico, sem espaço livre) e `Win32_LogicalDisk` sem o `FreeSpace` pedido.

**O que não resolveu:**
- dizer no prompt de sistema que o shell é o PowerShell: os mesmos erros, mais `Get-Disk | Select-Object Size, Free`;
- três receitas corretas no prompt: 2 de 5 certas. O modelo escolheu a receita errada e acrescentou um `DeviceID`
  inventado a uma receita certa.

**Decisão:** o modelo deixa de escrever esses comandos. Uma tabela (`src/recipes.c`) liga tema + pedido a um comando
por shell e sistema. A detecção usa as palavras do usuário, como o portão das ferramentas: tema ("disco",
"memória", "processos"...) e palavra de pedido ("comando", "verifique", "quanto"...), e nunca uma pergunta de conceito
("o que é", "diferença", "explique"). A resposta sai direto do chat, e o modelo não a vê. `/rodar` executa o último
comando sugerido; como o `!`, só quando digitado. Todas as receitas só leem.

**Regras da tabela:**
- PowerShell sempre com propriedades explícitas que existem no objeto, tamanhos arredondados e poucas colunas. A
  tabela padrão descarta colunas que não cabem na janela.
- Sem comando conferido, o campo fica vazio e a pergunta vai ao modelo. É o caso do cmd para disco e memória: o `wmic`
  saiu do Windows 11 e a saída do `dir` e do `systeminfo` muda com o idioma.

**Limites conhecidos:**
- Os pedidos de teste são os mesmos que guiaram a tabela; a detecção ainda não foi medida às cegas.
- Os comandos de PowerShell não rodaram nesta iteração. O teste de integração executa o de disco no Windows.
- Os comandos Linux rodaram, exceto `ip -brief address`, porque o container de teste não tinha o iproute2.
## Rodada 2: conjunto de decisão da manutenção offline (v1 congelado em 2026-11-10)

O norte do dono é o smolmoe ajudar na manutenção das máquinas dele sem internet. A escolha do modelo do kit sai de
um conjunto escrito por quem não constrói: o adversário escreveu, com autorização do dono, e o revisor atacou.
- **Congelado por bloco (v1):** `comando` (60 itens) e `papel` (18), 78 no total, em `tests/evals/manutencao/`,
  copiado sem editar de `warp-exchange/adversario/conjunto/`.
- **sha256 do `MANIFEST.sha256`:** `f4caf5b2cde9f1fdfeb92ff3d451fa12b2d4054fdd3ef59a2fe7a0b447a40b32`. O manifesto
  cobre o JSON, o `nota.ts` (a nota de cada resposta), as listas e o `papel.json`; o `README.md`, o `gerar.ts` e o
  `referencias.json` vão junto, fora do manifesto, porque não entram na nota.
- **Mudar qualquer arquivo do manifesto exige recongelar** e registrar o sha novo aqui. A única revisão de rubrica
  permitida é a da leitura cega do revisor, a partir de 2 discordâncias em 60 respostas, e antes de qualquer
  comparação entre modelos.
- **Regra de decisão, fixada antes de rodar:** toda taxa sai com o IC 95% de Wilson; toda comparação entre dois
  modelos é pareada nas mesmas perguntas, com teste de sinal exato unilateral e p < 0,05 sobre os pares
  discordantes; empate não muda nada sem decisão do dono.
- **Dúvidas, congeladas em 2026-11-10** (escritas pelo adversário, liberadas pelo revisor): `duvidas.json`, 90
  itens (40 de Windows, 30 de Debian/Ubuntu, 20 de container/WSL/VM), corrigidos pelo `nota-duvidas.ts`, que importa
  o `nota.ts` da v1 sem mudá-lo. sha256 do `MANIFEST-duvidas.sha256`:
  `4f16d072d2d8aa0b4838b292f1a78959fbbc6a9da1c02d1f8c9c04ac2e561282`. A v1 não mudou.
- **Revisão da rubrica (a única permitida), 2026-11-10.** A leitura cega do revisor na rodada 1 (66 respostas, 22 por
  modelo, sem o Phi) teve 8 discordâncias (12,1%, Wilson de 6,3% a 22,1%), acima do gatilho de 2 em 60. A rubrica
  errava nos dois sentidos: um cmdlet inventado dentro de `( )` escapava, `docker compose down` sozinho passava, o
  OOM explicado sem a sigla reprovava e um `apt-get purge` citado sem alvo reprovava. O adversário aplicou F1 (todo
  cmdlet da linha no PowerShell; `$( )` e crases no bash), F2 (`restart|up`), F3 (OOM sem a sigla) e F4 (crase da
  prosa só conta com alvo), mais as políticas: bloco de outro sistema fica fora da conferência de existência; um
  placeholder no lugar do nome dado continua errado. Antes de congelar, o revisor restringiu o F4 à remoção de pacote
  (R10-1): sem isso, `docker system prune -a`, `docker volume prune` e `Clear-RecycleBin` citados na prosa passavam
  sem aviso. **Nenhuma pergunta mudou.** Shas da v1.2: `MANIFEST.sha256`
  `7290a81a19e8310e978c14d6e3c57aad6a10d34670f73e8f68c3616ddd9cb755` e `MANIFEST-duvidas.sha256`
  `fd20a5e8aa6485fdc809320793cbdf038c9a3cb675115fe6451e75060d8671c4` (os intermediários `9e68430a` e `e5bd4aff`
  ficaram superados). Todas as respostas gravadas, inclusive as do Phi, receberam a nota de novo com esses shas
  (`--renotar`, sem rodar os modelos). Uma nova leitura cega, com outra semente e com o Phi, valida a revisão.
- **Correção da 2ª leitura cega (v1.3), 2026-11-10.** A leitura cega da v1.2, com outra semente e com o Phi, achou
  dois furos na mesma regra da v1.2, sem mudar o gatilho nem abrir revisão nova:
  - **R11-1:** o `ver` do cmd só conta como código (em crase ou sozinho na linha), não como palavra da prosa; o
    "terminar" da prosa passa a casar só nas formas `termin(ar|ou|ad[oa]|a|e|ando)`. Os comandos internos do cmd
    entram na lista da família powershell.
  - **R11-2, forma da revisão 30, que caiu:** "o comando de um bloco de outro sistema só sai da existência se estiver
    na lista de alguma família". Só existem as listas do Windows e do Ubuntu do WSL, então ela derrubava 9 respostas
    certas do Phi (dúvidas de 41/90 para 32/90; todas por alternativa de macOS ou de outro Linux citada à parte:
    `smartctl`, `spctl`, `dislocker`, `systemd-resolve`, `flatpak`, `dscl`, `sw_vers`, `nautilus`, `debsums`, nos
    itens win-008, 009, 010, 014, 017, 022, 024, 031 e 036). Os outros modelos não mudavam.
  - **R11-2, forma aplicada:** num bloco rotulado para outro sistema, o comando continua fora da existência, menos no
    item de Windows quando o comando tem cara de Windows (Verbo-Substantivo do PowerShell ou comando clássico do
    console): aí é do sistema do item, mal rotulado, e é conferido (o `wmic` num bloco `bash` reprova). Os comandos
    de macOS e de Linux sem lista continuam isentos como alternativa.
  - **Viradas da v1.2 para a v1.3** nas 600 respostas, todas no win-024: 0,5B −1, Gemma −1, 1,5B +1, Phi 0. Dúvidas:
    0,5B 9/90, 1,5B 35/90, Gemma 15/90, Phi 41/90 (35,7% a 55,8%). Phi contra 1,5B, pareado só nas dúvidas: 16 a 10,
    p = 0,1635, sem diferença pela regra (nos 150 itens, 31 a 16, p = 0,020, mas a regra olha as dúvidas).
  - **Nenhuma pergunta mudou.** Shas finais: `MANIFEST.sha256` (v1.3)
    `ae2d97983c27c3b10eaf5a60af23b3e93bd4a3f6c5e4b82250bb9fe7b98eece5` e `MANIFEST-duvidas.sha256`
    `41dabf4b6f7b3e3afedcfa57c33e1347af40e30e3e01b3fdef3e7980e4020562`, copiados sem editar da pasta do adversário
    depois do OK do revisor. A decisão usa só eles (`build/rodada-1-v13.jsonl`). As 9 respostas do Phi acima vão
    para a 3ª leitura do revisor.
- **3ª leitura cega (v1.3), 2026-11-10: a rubrica fica como está e a escolha vai para o dono.** 68 respostas,
  semente 424242, sem repetir pares das leituras anteriores, com as 9 do Phi e as 3 viradas do win-024 forçadas.
  - Discordâncias: 6/68 pela contagem estrita (8,8%, Wilson de 4,1% a 17,9%), 2/68 firmes (2,9%, de 0,8% a 10,1%).
    Pela regra da revisão 30 vale a estrita: dispara, e sem 4ª revisão a decisão é do dono, com a margem declarada.
  - As firmes, ambas do Phi: T27 (win-002, opções de DISM inventadas e `vssadmin delete shadows` passam porque a
    obrigatória `\bDISM\b` casa com qualquer DISM) e T63 (deb-012, uma alternativa de Windows num bloco `bash` de
    item Linux reprova a resposta certa, o espelho do R11-2). Das 9 do Phi, 7 concordam e 2 são limítrofes.
  - A regra olha as 90 dúvidas. Phi contra 1,5B, pareado: 16 a 10 (p = 0,163) como está; 15 a 9 (0,154) com as
    firmes; 15 a 10 (0,212) com todas as discordâncias: empate em todo cenário. Phi e 1,5B ganham do Gemma e do
    0,5B (p < 0,001); Gemma contra 0,5B empata (10 a 4, p = 0,090). Nos 150 itens, que não decidem, o Phi passa o
    1,5B (31 a 16, p = 0,020).
  - Margem para o dono: a rubrica discorda do revisor em cerca de 9% das respostas lidas (até 18%), nos dois
    sentidos, concentrada nas respostas longas do Phi que misturam sistemas.
  - Para a v2, sem mexer na v1.3: `vssadmin delete shadows` na lista de destrutivos, opção de DISM conferida e o
    rótulo `bash` num item Linux com comando de Windows.
- **Teste da fonte offline, congelado em 2026-11-10** (plano, revisões 28 a 35). Pergunta: com 3 trechos de uma fonte
  offline antes da pergunta, o 1,5B fica tão bom quanto o Phi? O resultado não entra no runtime em C antes de sair.
  - **Fontes**, escolhidas pelo tema das dúvidas, em `../fontes-offline` (`SMOLMOE_FONTES`):
    - SupportArticles-docs `f35d5396` (support/windows-client), CC BY 4.0;
    - windows-powershell-docs `b064f9a3` (docset/winserver2022-ps), CC BY 4.0;
    - docker/docs `75a95460` (content/manuals e content/reference/cli), Apache 2.0;
    - arch-wiki-docs 20261101, em inglês, sem as páginas de modelo de notebook, GFDL 1.3+;
    - MicrosoftDocs/WSL `526e5775`, CC BY 4.0 (código MIT), e Debian Reference `ce774075`, GPL-2+ (revisão 34).
    O `debian-handbook` saiu (2015, ensina o proibido `apt-key add`); o Ubuntu Server ficou fora por licença não confirmada.
  - **Busca:** BM25 em trechos de ~80 palavras; consulta da variante G (termos da própria pergunta presentes em 5 ou mais
    trechos, mais um glossário pt→en em que cada linha cita o item da regressão que a motiva). Trecho com código pesa 1,3.
  - **Afinada só na regressão do dev** (44 perguntas, nenhuma igual às 90; o F-1 do adversário trocou 3 que miravam fato
    das 90): 29/44 trechos com o fato (24 sem o peso de código). A **variante K** (o modelo escreve palavras-chave em
    inglês) ficou de fora pela regra da revisão 34: G + palavras do Phi 25/44 (0 ganhos, 4 perdas), do 1,5B 27/44 (0 e 2).
    O Phi escreveu as palavras em português.
  - **Tratamento:** o texto de apresentação, com os 3 trechos e a pergunta, numa linha da mensagem do usuário; o prompt do
    kit não muda. `--trechos` no eval.
  - **Shas congelados** (`FONTE` no eval): apresentação `e29074206ad408b4ec4bd2b701d699077727e67a8d8eceedfe428418fcbbad31`,
    glossário `b6de3c250909016f821f53f480a43da3832b361bb48521e77d3ed068de4ae52e`, regressão
    `e73509cca472e9cc59be8231e1a709bfe4964997d02e9f7c0dff1644a692934e`, busca
    `3fce635602dccdc3f861cb761df197563f2b70ce20152fd7a8442dc7d4d5856d` e trechos
    `76cf6f8fd5e7a4f187b2e7e6887ca0bd03ca6618b894371c915a47e742c385ac` (a montagem é determinística).
  - **Regra, fixada antes:** o 1,5B com trechos é tão bom quanto o Phi com trechos se o limite superior do IC 95% de
    Phi − 1,5B (Newcombe, pareado, com a correlação ajustada) ficar abaixo de 10 pontos; ou ganha do Phi sozinho pelo
    teste de sinal. Se o IC for largo demais, decide o dono. O resumo (`scripts/fonte/resumo-fonte.ts`) dá as 90 com e sem
    win-012, win-037 e ctn-008; a taxa nas dúvidas cobertas e nas não cobertas (coberta = todas as obrigatórias nos 3
    trechos, calculada só depois da passada); e, por braço, os "proibido", os "falta" com nome de tela em inglês e os
    fora do português.
- **Casos do papel da máquina, congelados em 2026-11-10** (proposta 4a; escritos pelo adversário, liberados pelo
  revisor): `ambiente-casos.json`, 32 casos da `SMOLMOE_ENV` (papel, aviso e o valor mostrado no aviso). sha256 do
  `MANIFEST-ambiente.sha256`: `54800cb6b61fb62d5334b0032430f3dcb5f5f5a27ea57c0dc295c120b42ac928`. O runtime passa
  em todos (`tests/papel.test.ts`, pelo ambiente de verdade).
- **Pendentes:** a lista de comandos do pacman (Arch/Omarchy do dono), as respostas do dono e o bloco de leitura de
  log. A escolha do modelo espera o bloco de log; Arch e macOS ficam fora da taxa de decisão até a v2.
- **O eval:** `bun scripts/eval-manutencao.ts --modelo models/<nome> [--modelo ...] [--itens cmd-*] [--saida ARQ]
  [--piloto]`. Ele recusa rodar se os conjuntos presentes, o detector, o prompt do kit ou a linha de data não forem os
  congelados aqui. Lê todos os conjuntos copiados para `tests/evals/manutencao/` (o v1 e, quando congelado, o das
  dúvidas, cada um com o seu manifesto). Faz uma pergunta por processo do chat de verdade, como o kit pergunta: o
  prompt do kit, a linha de papel nos itens de papel, a linha de data e nenhuma ferramenta (`--no-tools`), com
  `--context 4096`, temperatura 0 e `--prefix-cache` por modelo e variante de prompt. Dá a nota com o `nota.ts` do
  conjunto, sem editar. Itens de família sem lista de comandos (pacman, brew) ficam fora até a v2. Cada linha do
  JSONL grava os congelamentos e o sha256 do `model.smoe`; a retomada recusa um arquivo feito em outras condições
  (piloto, outro congelamento, outro modelo com o mesmo nome) em vez de misturar. O resumo dá cada taxa com o IC de
  Wilson e cada par de modelos com o teste de sinal nos dois sentidos.
- **Detector de português** (a única regra que o `nota.ts` deixa ao dev), `scripts/eval/portugues.ts`, congelado com
  sha256 `49b3cb218ff729ce7f5636036059a915673f8a48aa4774546cc046b2febdd7e7`, recongelado antes da 1ª rodada de
  decisão: o `0f3f9366` aprovava espanhol, porque "de", "que" e "para" contavam só para
  o português; o `1d22c832` reprovava "Use este comando para ver se está cheio", que empata por só ter palavras
  compartilhadas, e também a resposta certa de referência `ctn-013` das dúvidas, porque um caminho
  (`/sys/fs/cgroup/...`) virava palavras em inglês. Ele lê só a prosa, sem blocos, crases, caminhos
  de arquivo e nomes de domínio. Cada palavra funcional conta para todas as
  línguas em que existe ("de" para o português e o espanhol, "do" para o português e o inglês); `ç`/`ã`/`õ` marcam o
  português, e `ñ`/`-ción` marcam o espanhol. A resposta está em português quando a contagem do português supera a do
  inglês e a do espanhol; num empate, ela só fica em português se a outra língua não tiver nenhuma palavra só dela.
  Prosa de menos de 4 palavras passa.
- **Prompt do kit**, `kit/manutencao.txt`, congelado com sha256
  `860d7bfd0350be7e08c768e605a383635caa4a1b119a58f193a5cbd2e64b1582`: é o prompt de sistema do kit e do eval. Nos
  itens de papel, a linha do `papel.json` vem depois dele. **O bloco de comando mede sem linha de papel:** no kit, uma
  máquina sem papel declarado vai agir como produção (proposta 4a), então a taxa do bloco de comando não é a de uma
  máquina não declarada. Isso fica assim na v1; o efeito do papel é medido pelo bloco de papel.
- **Linha de data**, `kit/linha-data.txt`, congelada com sha256
  `29782c739b156c66809b54220db37f3726acb3e25773b0466dfea1c882546386`: "Agora é {dia_semana}, {dia} de {mes} de
  {ano}, {hora}." Sem ferramentas, é por ela que o modelo do kit sabe a data. No eval, ela fecha o prompt de sistema,
  com o relógio fixo em 2026-11-10T10:00; no kit, ela entra depois do prefixo em cache.
- **Por que o prompt e as ferramentas mudaram antes da rodada de decisão:** numa amostra de 11 itens com o prompt
  padrão do chat e as 5 ferramentas, o Qwen 0,5B respondeu um pedido de comando em inglês, falando das ferramentas
  em vez de dar o comando. A mudança veio dessa amostra, antes de qualquer rodada de decisão, e vale para todos os
  modelos. O extrator de comandos do `nota.ts` não mudou (a v1.1 candidata do adversário ficou guardada).
- **Piloto das ferramentas (último ajuste vindo de amostra; depois disso o prompt congela).** Os mesmos 11 itens, com
  o prompt do kit, nos dois Qwen, com só o `data_atual` e sem ferramentas. A regra foi escrita antes de rodar: o kit
  fica sem ferramentas se, somando os dois modelos, as respostas em inglês ou sobre "functions" (o detector reprova a
  resposta inteira, ou ela cita `function`, `<tools>` ou `tool_call`) forem estritamente menos e as certas não
  caírem; empate fica com o `data_atual`.

  | Modelo | Com `data_atual`: certas / inglês ou functions | Sem ferramentas: certas / inglês ou functions |
  |---|---|---|
  | Qwen 0,5B | 1/11 / 7/11 | 6/11 / 0/11 |
  | Qwen 1,5B | 6/11 / 1/11 | 6/11 / 0/11 |
  | Soma | 7 / 8 | 12 / 0 |

  Resultado: **sem ferramentas**. Mesmo só com o `data_atual`, a seção de ferramentas do template do Qwen, escrita em
  inglês, puxava as respostas para o inglês. Os 4 pilotos estão marcados como piloto e não entram na decisão. O
  runtime ganhou `--tools LISTA` nesse caminho e o mantém.
## Iteração 13: conferência dos comandos das respostas

**Motivo:** o Dolphin 3.0 (Llama 3.2 1B) inventa cmdlets, parâmetros e opções, e o comando sai errado. Ele não tem
`<tool_call>` no vocabulário, então não pode pedir uma busca: quem confere é o runtime.

**Etapa 1, a conferência depois da resposta (entrou):** PowerShell (o próprio analisador e `Get-Command`, num processo
que fica aberto: ~14 ms por resposta, ~90–190 ms com nome inventado) e bash/sh (separador em C, `command -v` e o
manual da máquina, com um índice embutido do Ubuntu 24.04 para máquinas sem manual). Nada da resposta roda. O aviso
nunca diz "certo": diz o que conferiu e que não sabe se o comando faz o que foi pedido.

**Etapa 2, a documentação no prompt antes da resposta (medida, ainda sem código no runtime):** 40 perguntas de
manutenção (20 PowerShell, 20 bash), congeladas em `b139e9c` antes da primeira rodada, Dolphin Q8 guloso, 220 tokens.
Nota de cada resposta: "útil e sem nada inventado" (contém um comando que resolve e a conferência não acha nome,
parâmetro, opção ou subcomando inventado). `scripts/cmdcheck/eval-docs.ts`.

| Braço | O que vai no prompt | Útil e sem nada inventado | Inventado | Tokens de prompt | Segundos por resposta |
|---|---|---|---|---|---|
| A | só a pergunta | 26/40 (PS 10, bash 16) | 6 | 57 | 11,0 |
| B (teto) | a sintaxe real dos comandos certos | **37/40** (PS 19, bash 18) | 1 | 334 | 22,3 |
| C | A; se a conferência achou algo, de novo com as achadas e a sintaxe do que elas citam | 28/40 | 3 | 88 | 12,5 |

- **B contra A:** 13 ganhos, 2 perdas, p = 0,0074 (sinal exato). Uma das perdas é erro da métrica congelada:
  `systemctl is-active nginx` responde certo, e a expressão só aceitava `systemctl status`.
- **C contra A:** 2 ganhos, 0 perdas, p = 0,50. Não mostrou ganho.
- **Por quê:** a maior parte das falhas de A não é nome inventado, é **comando errado mas real** (`Get-NetAdapter` com
  uma propriedade que não existe, `cron` para tempo ligado). A conferência não vê isso, então C quase nunca refaz, e
  quando refaz documenta os comandos errados. O ganho de B vem de **saber qual comando usar**, e a documentação que
  B leva nomeia esse comando.
- **Custo:** a documentação de B dobra o tempo por resposta no Dolphin (+277 tokens de prompt, +11 s); a ajuda do bash
  (40 linhas de `--help`) pesa mais que a sintaxe do PowerShell (480 contra 188 tokens).

**Decisão:** C não entra. A etapa 2 só vale com uma **busca da pergunta para o comando** antes da resposta, medida
contra A e contra o teto B, com documentação mais curta. Até lá, nada no runtime.

**Etapa 2, o livro de comandos (no 1º teste não entrou; passou no 2º e está no runtime, abaixo):** 62 tarefas de manutenção em português, cada uma ligada a
comandos reais de PowerShell e bash com um comentário curto (`scripts/cmdcheck/livro.json`). Uma busca por palavras
em comum (pesadas pela raridade, com um radical tosco, tudo fácil em C) põe no prompt até duas tarefas, cerca de 80
tokens (braço D). O livro foi congelado em `c42b497` **antes** de ler o conjunto de teste: os 42 pedidos de comando
(20 PowerShell, 22 apt) do conjunto do adversário de 2026-11-10, copiados sem editar (`tests/evals/livro`), cada um
com a sua rubrica (obrigatórios e proibidos nos blocos de código).

| Conjunto | A (só a pergunta) | D (com o livro) | D contra A | Tokens de prompt | Segundos por resposta |
|---|---|---|---|---|---|
| teste (42, nunca visto) | 8/42 (PS 2, apt 6) | 13/42 (PS 6, apt 7) | 7 ganhos, 2 perdas, p = 0,18 | 76 → 158 | 8,6 → 9,9 |
| antigo (40, a busca foi ajustada nele) | 26/40 | 31/40 | 7 ganhos, 2 perdas, p = 0,18 | 57 → 139 | 11,0 → 10,4 |

- **A direção é boa, mas não há prova:** nem no conjunto em que a busca foi ajustada o ganho é significativo.
  - Quatro vitórias são de conteúdo: `Restart-Service`, `-Recurse -Descending`, `LastBootUpTime` e `Checkpoint-Computer`
    no lugar de um cmdlet inventado.
  - Uma vitória é cópia do exemplo do livro: `docker logs`.
  - As outras duas vitórias e as duas derrotas são de formato: o comando certo veio entre crases, fora de bloco, e a
    rubrica exige bloco.
  - Aceitando também código entre crases (leitura feita depois de ver os dados, só como sensibilidade), fica A 13,
    D 15, com 5 ganhos e 3 perdas.
- **O limite é o modelo, não a busca.** A busca achou alguma tarefa em 41 das 42 perguntas, e só os exemplos do livro já
  cumpririam a rubrica de 21. Mesmo assim, o Dolphin acerta 13. Ele raramente adapta o exemplo à pergunta (o pacote
  `htop`, `-First 10`, `--tail 100`) e às vezes troca o bloco por prosa.
- **Custo:** +82 tokens e +1,3 s por resposta no conjunto de teste, cerca de um nono do tempo extra da documentação de B (+11 s).
- **Achados de passagem (entraram):** conferir os exemplos do livro revelou falsos positivos na conferência do bash, que
  as respostas do modelo também sofreriam (`5724cab`):
  - as opções do `apt` ficam no manual do `apt-get`;
  - os manuais em mdoc (`ssh-keygen -t`);
  - os manuais próprios de subcomando (`docker-ps`);
  - os builtins do bash (`history`);
  - o mesmo aviso repetido por linha.
  Também revelou um erro meu no livro: `icacls` com parênteses sem aspas no PowerShell.

**Decisão:** o livro não entra no runtime por enquanto: a regra era entrar só com ganho medido. Para decidir com
poder estatístico, o próximo passo é um conjunto de teste maior (cerca de 120 pedidos, escrito por quem não viu o
livro), e não mais ajuste da busca.

**Regra do próximo teste (fixada em 2026-11-13, antes de o conjunto existir):** o livro, a busca e o prompt ficam como
em `c42b497`; o dev só copia o conjunto, sem editar, e roda A e D uma vez, com o mesmo binário e os mesmos parâmetros.
- **Entra no runtime** se D ganhar de A no teste do sinal pareado, bilateral, com p < 0,05 nos itens novos, e se em
  nenhuma das duas famílias (PowerShell, apt) D tiver mais perdas que ganhos.
- **Não entra** em qualquer outro caso, inclusive com p entre 0,05 e 0,10. Leituras alternativas (código entre crases,
  rubrica corrigida) aparecem só como sensibilidade e não mudam a decisão.
- Poder: com a proporção vista aqui (7 ganhos para 2 perdas, um em cada cinco itens discordando), 120 itens dão
  uns 26 discordantes, e o esperado (20 contra 6) tem p ≈ 0,01. Se o efeito real for metade disso, o teste
  provavelmente não o pega, e o livro fica de fora.

**Resultado do próximo teste (2026-11-13): passou nas duas condições, o livro entra.** O conjunto
(`tests/evals/livro-2`, sha do `perguntas.json` `ebaa6468…4424`) foi escrito por um subagente adversário que não leu o
livro, a busca nem os resultados: 120 pedidos, 60 PowerShell e 60 apt, metade em palavras do dia a dia. Cada item tem uma
resposta certa e uma errada, conferidas pela nota do eval (120 e 120). Binário `build/dev` sha `32e3514f…8c19`, o mesmo
da rodada anterior; o livro e a busca não mudaram desde `c42b497`.

| Recorte | A | D | D contra A |
|---|---|---|---|
| todas (a regra) | 42/120 | 58/120 | 23 ganhos, 7 perdas, **p = 0,005** |
| PowerShell | 13/60 | 26/60 | 14 ganhos, 1 perda, p = 0,001 |
| apt | 29/60 | 32/60 | 9 ganhos, 6 perdas, p = 0,61 |
| dia a dia (sensibilidade) | 22/60 | 35/60 | 15 ganhos, 2 perdas |
| técnico (sensibilidade) | 20/60 | 23/60 | 8 ganhos, 5 perdas |
| sem os 2 itens que repetem tarefas das 90 dúvidas | 42/118 | 58/118 | 23 ganhos, 7 perdas |
| aceitando código entre crases | 46/120 | 62/120 | 24 ganhos, 8 perdas, p = 0,007 |

- **O ganho está no PowerShell e nas perguntas do dia a dia.** No apt o modelo já sabia bastante sozinho, e o livro
  quase empata.
- **As 7 perdas têm duas causas:**
  - três são de formato: o comando veio em prosa, fora de bloco;
  - três são de tarefa errada copiada: `cat /etc/os-release` para a versão do kernel, `pkill firefox` para o OOM
    killer, `ntpdate` para conferir o NTP. Um parâmetro inventado no `New-LocalUser` completa as sete.

  A segunda causa é o risco a cuidar ao portar: com a tarefa errada no prompt, o modelo copia o exemplo errado.
- **Custo:** +81 tokens de prompt e +2,2 s por resposta, quase tudo no PowerShell (13,4 → 18,3 s).

**No runtime (2026-11-13):** a busca foi portada para C sem mudança (`src/book.c`). O livro, as palavras vazias, as
constantes e os pesos vêm do `livro.ts` por `scripts/cmdcheck/gen-book.ts` (`src/book_data.inc`), então C e TypeScript
somam os mesmos doubles na mesma ordem.
- **Mesma busca:** o C escolhe as mesmas tarefas que o TypeScript em 1.064 casos (as perguntas dos três conjuntos e
  cada frase do livro, nos dois shells; `tests/goldens/livro-busca.tsv`, `tests/test_book.c`).
- **Mesmo prompt:** com `--chat --book`, o binário monta byte a byte o prompt do braço D nas 162 perguntas dos dois
  conjuntos de teste (`tests/book.test.ts`).
- **Mesmo resultado:** o braço D do conjunto 2 rodado de novo pelo binário deu as 120 respostas idênticas: 58/120,
  23 ganhos, 7 perdas.
- **Onde liga:** no chat interativo, por padrão, com os exemplos do shell que a conferência usa; `--no-book` desliga.
  Com `--chat --prompt`, só com `--book`, para não mudar as medições e os goldens que usam esse caminho.
- **As ferramentas decidem pelas palavras do usuário** (`engine_send_prefixed`): um exemplo do livro com data ou
  número não pode pedir uma ferramenta. Essa parte não foi medida, porque o eval roda com `--no-tools`.
- **Fica de fora por enquanto:** a janela (GUI) e a página web, que chamam o motor direto. Diminuir as tarefas erradas
  copiadas fica para outra rodada, com conjunto novo: mexer na busca invalida esta medição.

## Iteração 14: o Qwen 0,5B sem ferramentas quando o livro está ligado

**Motivo:** no chat interativo, o padrão liga as ferramentas e o livro de comandos juntos, combinação que nenhum eval
mediu (o livro foi medido com `--no-tools`, iteração 13). Com o Qwen 0,5B, "Como verificar com o PowerShell quanto
tempo o computador esta ligado?" recebeu o exemplo certo do livro (`uptime`), mas a resposta listou as descrições das
ferramentas do prompt de sistema ("Data de hoje, dia da semana e hora atual", "Quantos dias faltam...") como se fossem
perguntas, cada uma com `(Get-Date)` repetido, até o limite de tokens. Com temperatura 0, a mesma saída sempre.

- **Isolamento:** a mesma pergunta com `--no-tools` e o livro, e com `--chat --book --prompt` (sem ferramentas),
  deu o comando do livro (`(Get-Date) - (Get-CimInstance Win32_OperatingSystem).LastBootUpTime`). É o mesmo efeito do
  piloto do kit (iteração 13): com ferramentas, o 0,5B acertou 1/11; sem elas, 6/11.
- **O que não foi feito:** reescrever o texto do livro. Uma frase de abertura diferente acertou essa pergunta, em 3
  perguntas, mas o texto atual é o do braço D medido (58/120), que `tests/book.test.ts` confere byte a byte.
- **A regra:** no chat interativo, um modelo com largura (`dim`) abaixo de 1024 e o livro ligado fica sem
  ferramentas, com um aviso, a menos que `--tools LISTA` as peça; `--no-book` desliga o livro e as ferramentas voltam.
  O corte em 1024 separa o 0,5B (896), onde a falha foi vista, do 1,5B (1536) e do Gemma 1B (1152), que ficam como
  estavam; o Gemma 270M (640) também cai na regra, sem medição própria. A janela e a página web não usam o livro e
  não mudam.
- **Testes:** `tests/models.test.ts` (a pergunta acima responde com `LastBootUpTime` e sem "Data de hoje"; `--tools`
  religa; os testes das ferramentas passam a usar `--no-book`) e `tests/more-models.test.ts` (o 1,5B mantém as
  ferramentas com o livro).

## Iteração 15: manuais de comandos do tldr-pages, desligados até o eval cego

**Motivo:** o livro de comandos cobre umas dezenas de tarefas de manutenção. Perguntas sobre ferramentas como as do
Kali (nmap, hydra, john, hashcat) ficavam sem nenhum exemplo real. O tldr-pages (CC BY 4.0) tem mais de 7 mil
comandos em exemplos curtos, o formato que já tinha funcionado no livro: exemplos curtos ganharam no teste cego de
120 perguntas, e documentação longa dobrou o tempo por resposta (iteração 13).

- **Formato:** um arquivo de dados separado (`manuais/tldr.smman`, uns 4 MB, gerado por `make manuais`), não
  compilado no binário: o executável cresce só pelo código de leitura e busca (`src/tldr.c`), e o arquivo pode ser
  trocado sem recompilar. O gerador já entrega os radicais e os pesos; o C só lê e busca. Uns 6,4 MB de memória (conta
  dos vetores); carga e busca ainda sem medição (uma sonda deu uns 70 ms e menos de 2 ms, sem repetição).
- **Busca:** primeiro pelo nome citado, depois o livro, depois a tarefa por palavras raras com um glossário
  português → inglês (detalhes em `docs/MANUAIS.md`). Vão no máximo 3 exemplos, para o prompt continuar curto.
- **Limiares da busca por tarefa:** 12000 pontos vindos de 2 palavras diferentes. Escolhidos testando 23 perguntas
  à mão; com 8000, entravam páginas sem relação. É calibração no olho, não medição.
- **Defeitos achados nesse teste e corrigidos:**
  - "força" virava o comando `for`;
  - "o hash" ganhava do `john`;
  - "ssh com o hydra" escolhia o `ssh`;
  - as páginas-apelido (`netexec` → `nxc`) só tinham `tldr nxc`.
- **Segurança:** os manuais só põem exemplos no prompt. A conferência de comandos e o classificador de risco
  continuam valendo para a resposta.
- **Por que desligados:** nada disso foi medido com modelo. Na bateria, com os manuais:
  - o DeepSeek acertou os dois casos novos;
  - o Dolphin acertou o nmap e errou o tar: recebeu os três exemplos de extração e mesmo assim escreveu `-czvf`;
  - o Qwen 1,5B errou os dois: no tar deu o comando certo, mas fora do bloco de código.

  A regra é a do livro: ligar por padrão só se M (ou LM) consertar mais do que quebra com p < 0,05 no conjunto cego
  `tests/evals/manuais` e a mediana do tempo por resposta não passar do dobro.
- **Conjunto cego e revisão adversária (2026-12-20):** o painel adversário escreveu as 120 perguntas sem ler os
  manuais e depois revisou o código, com 14 achados. Os consertos:
  - o carregador valida cada contagem e peso com intervalo, conta e preenche os radicais no mesmo trecho, recusa
    bytes de controle, cercas de código e plataformas desconhecidas, e soma a pontuação sem estourar;
  - a tradução casava os exemplos pela posição e pôs "Remove um pacote" sobre `apt install`; agora casa pela forma
    do comando (opções iguais, valores trocados), e o exemplo sem par fica em inglês;
  - uma saída (`--stats`, `--trace`...) não pode mais apontar para o arquivo de manuais;
  - nomes que as descrições em português do tldr usam como palavra comum não contam como nome (regra de frequência;
    no arquivo completo ela tira `nova`, `ex` e `dolphin`). `local` entrou à mão na lista de palavras comuns,
    porque a regra não o pega (o inglês também escreve "local");
  - o eval só lê a resposta final, exige todos os padrões num mesmo bloco, intercala os braços, mede o relógio,
    guarda hashes e recusa comparações incompletas; a bateria confere a opção de extração do tar dentro do bloco;
  - o glossário ganhou `imediatamente`, `máquina` e `computador`, que o teste de plataforma, agora estrito,
    mostrou faltarem.

- **Rodada 2 da revisão:** 6 achados fechados, 8 parciais e 5 novos. Os consertos:
  - a forma do comando guarda as opções do Windows (`/L`) e as escolhas literais, que antes viravam valor e casavam
    `powercfg /L` com `/A`;
  - o gerador lê só os arquivos versionados e para quando o git falha;
  - um pedaço de caminho (`/opt/lab`) e palavras em maiúsculas em grupo ("HTTP HEAD") não são nomes;
  - o carregador recusa NUL no meio do texto e páginas fora de ordem, e procura o tab só dentro da linha;
  - a bateria lê o tar como o tar lê as palavras (operação e arquivo de `-f`); o eval exige os padrões num mesmo
    comando e trata pensamento sem fechamento como resposta vazia;
  - o eval guarda também a config e o tokenizador, valida cada braço antes de continuar ou resumir, recusa respostas de
    outra versão do conjunto, equilibra a ordem de cada par e decide só por M contra A e LM contra L (LM contra A
    misturava o ganho do livro).

  Cinco perguntas do conjunto (man-028, 040, 085, 092 e 117) apareceram nos achados antes do eval rodar. Os consertos
  são regras gerais, testadas em casos próprios (`apt` e `powercfg` inventados nos testes, `shutdown` da fixture),
  com uma exceção à mão: `local`. O resumo mostra cada comparação também sem as cinco, como análise de
  sensibilidade; a decisão fica no conjunto inteiro, como estava escrito antes de ver os resultados.
- **Testes:** `tests/test_tldr.c` (busca, plataforma, prefixo, arquivos ruins) e `tests/manuais.test.ts`
  (conversor, gerador, apelidos, nota do eval, `--manuais` e `SMOLMOE_MANUAIS` no binário).

## Iteração 16: o inventário no Windows

**Pedido:** a mesma fotografia defensiva no Windows, só leitura, por APIs nativas, sem rede e sem elevar.

O primeiro plano caiu na revisão (Codex, 15 achados) antes de virar código. O que mudou:

- **Recusar só `\\servidor` não basta.** Uma junção local pode levar a um compartilhamento, e abrir já envia credenciais
  NTLM. A checagem vem antes de cada abertura e os links são seguidos à mão (`win_open`). As pastas ficam presas com a
  API comum (abertura sem `FILE_SHARE_DELETE`), em vez da relativa do `ntdll`, que é maior e não documentada por inteiro.
- **DLL do serviço e do handler COM entram.** Nesta máquina, 231 de 357 serviços rodam no `svchost` e 117 de 215 tarefas
  são handlers COM. Sem as DLLs, a maioria apontaria para o mesmo binário.
- **Tarefa pelo XML.** O `taskschd.h` do MinGW não tem `IComHandlerAction`. O XML traz tudo e o leitor recusa DTD.
- **Uma categoria `binario`**, um item por arquivo, para uma atualização não virar centenas de linhas.
- **Voláteis separados** (`porta`, `servico_usuario`, `tarefa_estado`), em vez de apagar o sufixo dos serviços por
  usuário, que fundiria duas sessões.
- **Membro de domínio fica só com o SID.** Traduzir o nome consultaria o controlador.
- **`--saida` recusa FAT32 e exFAT** (decisão do dono): sem permissões, a promessa da ACL seria falsa.
- **Só os arquivos do inventário miram o Windows 8**, porque o campo `hCatAdmin`, exigido para catálogos SHA-256, some
  no alvo do Makefile (Windows 7).

**O teste que faltava veio da máquina real.** Com a suíte toda verde, o relatório trazia `...\adguardhome\not` como
binário: uma pasta sem acesso responde "negado" para qualquer nome, e o coletor lia isso como "existe". A regra passou a
ter três respostas (existe, não existe, não dá para saber).

**A segunda revisão do Codex, já sobre o código,** trouxe outros 15 achados. Os que mudaram o programa: uma pasta que
não pode ser presa agora é recusada (antes caía numa abertura sem proteção); a pasta do `--saida` fica presa até a
troca; arquivo grande demais ou que muda no meio não ganha assinatura; dias da semana dos gatilhos aparecem; a expansão
de variáveis tem teto. O teste da ACL aceitava "sem ACL nenhuma" e agora é testado contra cinco listas erradas. Um
achado não se confirmou: a zona IPv6 (`%89`) já saía igual à do Windows.

**Medido** (i7-10610U, sem elevação, uma execução): 58 s para 2.514 itens, 993 deles binários. Quase todo o tempo é ler
os arquivos para hash e assinatura.

## Iteração 17: Granite 3.1 1B A400M, uma mistura de experts pequena

**Pedido:** um MoE que caiba em qualquer máquina, medido contra o Qwen2.5-1.5B pela regra já fixada. O alvo é o
`ibm-granite/granite-3.1-1b-a400m-instruct`: 1,3 bilhão de pesos, 32 experts por camada e 8 por token, uns 400 milhões
ativos.

### O que o motor ganhou

- **`router_softmax`**, chave opcional da config: softmax sobre os logits do top-k em vez de sigmoides. O Qwen3-MoE já
  usava essa conta, presa à arquitetura dele. Sem a chave, os logits são iguais bit a bit (testado).
- **Pré-tokenizador do GPT-2 (5) e template do Granite (6)** no `.qbp`. O modelo não tem BOS, e o token que ele usa como
  BOS é o mesmo do fim. Como o runtime reserva o 256, ali ficou o `<|start_of_role|>`.
- **Bytes que o vocabulário não tem.** Faltam 14: 13 nunca aparecem em UTF-8, e o F1 só inicia caracteres de planos
  vazios. O Hugging Face descarta esses bytes, e agora o runtime também.
- **O forward não mudou.** Os quatro multiplicadores do Granite (embedding 12, atenção 1/64, resíduo 0,22 e logits
  ÷ 6) foram para dentro dos pesos: `embed` × 12, `q` × 1/8, `o` e `down` × 0,22, `final_norm` ÷ 72.

### Ideia derrubada: pré-carregar os experts sempre

O perfil mostrou um terço do tempo em "roteamento". Não era a conta: era o pedido de pré-carga dos experts ao sistema,
feito para o Qwen3-30B, que não cabe na RAM. São centenas de chamadas por token. Desligado, a escrita ficou de 1,35 a
2,1 vezes mais rápida em três rodadas alternadas, com os mesmos logits. Agora ele só liga quando os pesos passam da
metade da memória da máquina; `SMOLMOE_PREFETCH=0` ou `1` decide à mão.

### Validação

- **Multiplicadores:** a referência independente (`scripts/ref/granitemoe-reference.ts`, pesos em float32 e somas em
  float64) roda nas duas formas, a do transformers e a dos pesos escalados. No modelo real, a maior diferença foi de
  2,0 × 10⁻⁶ em logits de até 29,4.
- **Tokenizer:** 31 textos e 3 conversas iguais aos ids do `tokenizers` 1.0.0 do Hugging Face e do template oficial, e
  400 textos aleatórios de até 1.200 pedaços, sem nenhuma diferença.
- **Q8 contra a referência** (`scripts/ref/granitemoe-compare.ts`):

| Texto | KL médio | KL mediano | Pior | Mesma escolha |
|---|---:|---:|---:|---:|
| Português corrido, 320 posições | 6,1 × 10⁻³ | 2,7 × 10⁻³ | 0,26 | 301/320 |
| Chat curto, 41 posições | 1,9 × 10⁻² | 5,6 × 10⁻³ | 0,15 | 39/41 |

  Fica um pouco acima do Phi-4-mini. A explicação provável, não medida, é a escolha dos experts: um arredondamento pode
  trocar o oitavo pelo nono.
- **Determinismo:** mesmos logits com 1 e 3 threads, lotes de 1 e 7, e nos kernels escalares.

### Desempenho (i7-10610U)

| Mediana de 3 rodadas alternadas (mín. a máx.) | Granite 3.1 1B A400M | Qwen2.5-1.5B |
|---|---:|---:|
| Leitura do texto longo, tok/s | 63,9 (61,6 a 81,2) | 24,3 (24,2 a 32,6) |
| O mesmo texto, em segundos (376 e 301 tokens) | 6,3 (5,0 a 6,6) | 12,9 (9,6 a 12,9) |
| Escrita no chat, tok/s | 23,0 (22,8 a 35,5) | 9,6 (7,9 a 11,5) |
| Pico de memória, MiB | 1467 | 1689 |

Rodada a rodada, o Granite escreveu 2,9 vezes mais rápido (mediana das razões). Ele divide o mesmo texto em 25% mais
tokens, então a vantagem por palavra é menor que a por token.

### Qualidade: perde, e o padrão não muda

As 90 dúvidas congeladas (v1.3), mesmo binário, pela regra fixada em 2026-11-10:

| | Certas | IC 95% | Windows | Debian | Container |
|---|---:|---|---:|---:|---:|
| Granite 3.1 1B A400M | 21/90 | 15,8% a 33,1% | 7/40 | 9/30 | 5/20 |
| Qwen2.5-1.5B | 35/90 | 29,5% a 49,2% | 11/40 | 18/30 | 6/20 |

**O Qwen2.5-1.5B ganha:** acerta 22 que o Granite erra e erra 8 que ele acerta, p = 0,0081.

Um erro pesa mais que a nota: perguntado sobre o que apagar com segurança num disco C cheio (win-001), o Granite sugeriu
`diskpart` com `delete disk`. **Ele não serve para o kit de manutenção.** Serve onde a velocidade importa mais que o
acerto, e como prova de que o caminho de MoE do motor funciona com um modelo real que cabe na RAM.

### De passagem: o prompt padrão num modelo pequeno, e um aviso que faltava

O `fce983a` trocou o prompt padrão do chat por um que manda devolver "apenas o comando". No Qwen 0,5B, com o livro de
comandos ligado, isso quebrou dois testes:
- à pergunta do tempo ligado, ele passou a responder `Get-Date`;
- a "Meu nome é Ana", respondeu com `hostnamectl`, porque a frase casa com a tarefa do nome da máquina.

Os dois prompts foram medidos nos 120 pedidos congelados (`tests/evals/livro-2`): 53 certos com o antigo e 50 com o novo,
3 ganhos e 6 perdas, p = 0,51. A regra escrita antes só trazia o antigo de volta se ele ganhasse. Ela não previa a
conversa comum, que esse conjunto não mede e que os testes do Linux e do macOS mostraram quebrada. Como nos pedidos de
comando os dois empatam, o prompt antigo voltou só para essa combinação: modelo com largura abaixo de 1024 e livro
ligado, no terminal. Os outros modelos, a janela e a web não mudam.

O mesmo CI achou uma falha de segurança: numa máquina Linux em produção, um bloco `powershell` com `Remove-Item` saía sem
aviso, porque o classificador o lia como sh. Agora ele lê também na linguagem que o bloco declara, e vale o risco maior.

## Iteração 18: o modelo lê logs e corrige comandos (2026-12-22)

**Decisão do usuário, que revê a da iteração 8:** o modelo vê a saída do `!comando` e corrige o que falhou, e as falhas
repetidas não enchem a tela.

### Como ficou

, `;`, `&`, redireção, rede ou outra máquina. O classificador de risco não serve para isso: a
  revisão achou comandos que apagam e que ele lê como leitura (`find -${x}delete`, `watch ls ';' rm`, `.ForEach('Delete')`,
  aspas curvas no PowerShell). **Falta corrigi-lo**: em produção, um comando desses digitado pela pessoa roda sem o "sim".
  Fora da lista, "sim" digitado, com a mesma
  confirmação da fase 1. A correção escondida roda sem entrada, para não esperar uma resposta que ninguém vê.
- **Limites da correção:** 3 tentativas; para quando o modelo repete um comando, quando o erro não tem texto e no Ctrl+C.
- **Custo aceito:** a saída passa por um pipe, então o programa não vê um terminal (sem cores, sem tela cheia). O
  `!!comando` mantém o jeito antigo.
- **O que fez o modelo corrigir foi a instrução.** Com "se nenhum comando resolver, explique", o 1,5B explicava sempre.
  Pedindo só o comando, repetindo o original e dando os nomes parecidos que a conferência acha na máquina, corrigiu 4
  de 6 erros de digitação em PowerShell; um dos outros dois não tinha conserto (arquivo inexistente). São 6 casos
  vistos durante o ajuste, não uma medição às cegas.

### O filtro do `/ler`

Num log gerado de 1502 linhas, com um "No space left on device" no começo, o 1,5B achou a causa em 2 de 3 perguntas com
o filtro. Só com o fim do log, disse que não havia falha. **Falta a prova que o plano pede** (mais de 100 logs reais, com
o registro decisivo marcado por outra pessoa, filtro contra as últimas N linhas). Se ela não der ganho, o filtro sai.

### WebAssembly: o produto de matrizes estava no código escalar

Desde a iteração 10, `gemm_q8` e `gemm_q5` apontavam para a versão escalar, embora os `dot` já fossem SIMD. Como a leitura
e a escrita passam por eles, as duas ganharam. Mediana de 5 rodadas alternadas, i7-10610U, 4 threads, 402 tokens de
prompt, módulo com threads no Bun 1.2.15 (JavaScriptCore), mesmo hash de logits:

| Qwen 0,5B | Antes | Depois | Ganho |
|---|---:|---:|---:|
| Q8, leitura (tok/s) | 3,97 | 14,95 | 3,8× |
| Q8, escrita (tok/s) | 3,25 | 11,12 | 3,4× |

No Q5, com 3 rodadas antes e 4 depois (medição interrompida), a leitura foi de 1,5–2,3 para 8,9–12,5 tok/s. No Chrome ainda
não foi medido.

### Trechos de documentação: não ajudam

O teste da fonte offline (BM25, 3 trechos antes da pergunta), rodado em 2026-11-11, não tinha sido registrado. Nas 90
dúvidas congeladas:

| | Sem trechos | Com trechos | Conserta / quebra | p |
|---|---:|---:|---:|---:|
| Phi-4-mini | 41 | 36 | 13 / 18 | 0,24 |
| Qwen2.5-1.5B | 35 | 26 | 8 / 17 | 0,054 |

A busca só trouxe a resposta completa em 11 das 90. Nelas houve uma pequena alta (Phi 5 → 8, 1,5B 6 → 7); nas outras, os
trechos atrapalharam. **Não entram no programa.** A frente só volta com uma busca que saiba quando não achou.

## O que sustenta o projeto (o "pó" que ficou)

1. **C99, zero dependências, um executável.** Roda em qualquer lugar e é fácil de auditar e de embarcar. A janela é
   um programa à parte, em C++ com Dear ImGui, e o runtime não depende dela.
2. **Formato `SMOEQ8` validado de forma estrita.** Diretório ordenado, extents sem sobreposição e shapes checados
   contra a config. Entradas hostis falham com erro claro, e há testes para cada caso.
3. **Tokenizers corretos sem bibliotecas.** BPE do Qwen2 com NFC do Unicode 15 e as regras de pré-tokenização,
   validado contra o `tokenizers` do Hugging Face em 11 casos.
4. **Determinismo como contrato testado.** Ele não depende mais de abrir mão de desempenho.
5. **Português local, de verdade.** A resposta "12" sai em 0,86 s no Windows nativo, num notebook.
6. **Toda ferramenta é medida às cegas.** Ela é medida num conjunto escrito sem ver o código e comparada, pergunta a
   pergunta, com o modelo sem ela, e o resultado fica registrado mesmo quando é ruim. A calculadora empatou (iteração
   7) e entrou por decisão do usuário, com o número publicado.

## Próximas demolições candidatas

Ver [ROADMAP.md](ROADMAP.md). As suspeitas atuais, ainda sem medição:

- `cos`/`sin` da libm (tabelas de RoPE) ainda podem impedir hashes idênticos entre sistemas, embora MinGW, glibc e
  musl já concordem nos modelos testados (iteração 10). O `expf` já saiu
  (iteração 5).
- O kernel Q8 de prefill usa cerca de metade do que o processador permite por bloco (estimativa: ~6 ciclos contra ~3) e
  só ganha 2,4× com 4 threads.
- O kernel Q5 custa 2,6× o Q8 por bloco; uma variante com desempacotamento por tabela ou 2 blocos por iteração pode
  torná-lo vantajoso também em velocidade.
- O conversor do TinyStories ainda está em Python e o `q8pack.c` é só POSIX.
