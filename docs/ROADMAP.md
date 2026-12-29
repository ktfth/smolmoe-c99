# Roadmap

Ordem definida por impacto no objetivo (eficiência em produção) dividido pelo risco. Cada item só fecha com medição
antes/depois registrada em [DECISIONS.md](DECISIONS.md).

## Runtime de próxima geração

A [auditoria](ARCHITECTURE.md), a [baseline](BASELINE.md), a [pesquisa](RESEARCH.md) e os
[experimentos](EXPERIMENTS.md) registram o ponto de partida e os primeiros resultados locais.

1. **VALIDATED: medição inicial.** Fixar modelo, artefato, CPU, contexto e seed. Usar a mesma máquina para A/B de prefill e decode. Repetir em ARM64 e x86_64 antes de generalizar.
2. **PARTIAL: cache de prefixos.** O cache exato já alcançou a meta para os prefixos testados do Qwen 0,5B. Medir corrigindo o custo de verificação da identidade em modelos maiores. Avaliar compartilhamento por blocos e descarte LRU somente com carga de várias sessões.
3. **EXPERIMENTAL: geração JSON e schema plano.** A CLI aplica um perfil restrito de JSON Schema com tipos escalares, enums de strings e campos obrigatórios. A [filtragem pelo primeiro byte](EXPERIMENTS.md#filtragem-pelo-primeiro-byte-da-máscara) acelerou o decode nos dois Qwen avaliados. Objetos aninhados, arrays e gramáticas gerais ainda exigem validação de custo, conclusão e qualidade. A geração livre continua como padrão.
4. **PARTIAL: desempenho e quantização.** Perfil aponta FFN como candidato inicial. Medir Q8 e Q5 sob os mesmos dados. Um protótipo de LUT ou AWQ precisa de calibração separada, comparação escalar e ganho ponta a ponta antes de alterar o formato ou o despacho.
5. **PARTIAL: memória e MoE.** Usar as contagens de roteamento para montar uma análise de reutilização. Medir faults, RSS e I/O sob pressão antes de retomar cache próprio de pesos. Comparar KV f16 à referência f32 com recuperação e perplexidade antes de paginação, sinks e KIVI.
6. **MISSING: especulação greedy.** Validar o vocabulário e medir propostas de 1 a 8 tokens. Só avançar para amostragem residual após paridade greedy e custo dos dois forwards medido no mesmo núcleo.
7. **PARTIAL: distribuição e embedding.** Estabilizar ownership e erros da API C antes de adicionar Lua e LÖVE2D. Evoluir o bundle existente com um manifesto e usar medições de recursos para priorizar um planejador opt-in.

## Hipóteses anteriores de eficiência

A lista preserva as prioridades da iteração 5 de [DECISIONS.md](DECISIONS.md). Cache do sistema, NEON com SDOT e
KV f16 já existem. Naquela medição, produto de matrizes representou 70% do prefill e atenção, 13%.

0. **Kernel de matrizes do prefill.** Ele usa cerca de metade do que o processador permite por bloco e só ganha 2,4×
   com 4 threads. Caminhos a medir:
   - blocos de registradores (várias linhas × vários tokens);
   - FMA com `fmaf` no escalar, o que mantém a identidade bit a bit;
   - threads lógicas no prefill (8 threads deram +13%) e físicas na escrita.
1. **Atenção vetorizada** (13% do prefill): produto escalar e soma ponderada em AVX2, e softmax com a exponencial
   própria em 8 lanes.
2. **Esconder o custo das ferramentas na abertura do chat.** As declarações custam cerca de 5 s de prefill a cada
   abertura (DECISIONS, iteração 4); os itens 0 e 1 já reduzem isso. Há dois caminhos:
   - Fazer o prefill do prompt de sistema numa thread enquanto o usuário digita a primeira mensagem. No uso
     interativo, o custo some.
   - Gravar o cache KV desse prefixo fixo junto com o executável (cerca de 7 MB) e mapeá-lo na partida.
3. **`sin`/`cos` próprios nas tabelas de RoPE.** É o último uso da libm no caminho do modelo (o `expf` saiu na
   iteração 5). Sem ele, os hashes ficam idênticos entre sistemas operacionais e a suíte pode fixar hashes-ouro. Na
   prática, MinGW, glibc e musl (WebAssembly) já dão o mesmo hash no TinyStories e no Qwen (iteração 10). Falta a
   garantia formal.
4. **Kernel Q5 mais barato.** O Q5 já existe e economiza 39% de memória por +1,7% de perplexidade, mas custa 2,6× o Q8
   por bloco e não acelera neste notebook (ver DECISIONS, iteração 2). Opções: dois blocos por iteração
   compartilhando a expansão dos bits altos, ou um layout com os bits altos já intercalados para SIMD.
5. **Q4 com escalas por sub-bloco (estilo K-quant)**, só junto com modelos de 1,5B+. O Q4 simples custou +21% de
   perplexidade no 0,5B e foi removido.
6. **NEON com `SDOT` (ARMv8.2).** Os kernels NEON já existem (DECISIONS, iteração 9): 2,6× a 3,7× sobre o escalar
   no Apple M2. A instrução `SDOT` faz num passo a soma de 4 produtos de cada lane, a mesma conta, e quase todo
   celular desde 2018 a tem. Pede detecção em tempo de execução (`getauxval` no Linux e no Android, `sysctl` no
   macOS) e uma medição num celular de verdade.
7. **Cache KV em F16.** Metade da memória e da banda em contextos longos.

## Funções no chat: o que a medição deixou aberto

Detalhes em DECISIONS, iteração 4. Cada correção só conta com um **conjunto novo de perguntas, escrito antes de
rodar**: os dois atuais já serviram para decidir.

1. **Conversa longa.** No meio de uma sessão, o modelo deixa de chamar `data_atual` e inventa a hora.
2. **Chamada descartada que vira texto.** Na segunda tentativa, o modelo às vezes escreve o JSON da chamada para o
   usuário. Uma alternativa a medir é responder à chamada com um erro de ferramenta, em vez de desfazer a resposta.
3. **Lacunas do portão e do `dias_ate`.** Falta "ano" na lista de palavras, e falta entender dia da semana
   ("até sexta").
4. **Ferramentas do usuário** (`tools` no estilo OpenAI) junto com o servidor local.
5. **Medir a qualidade das ferramentas no Phi-4-mini.** O runtime passou a reconhecer o formato de chamada do
   tokenizer Phi na v0.5.0; falta medir o próprio modelo num conjunto novo de perguntas.

## `!comando` no chat: o que falta testar

1. **A janela padrão do Git Bash (mintty).** Ela não dá um console aos programas do Windows: o chat recebe o teclado
   por um pipe, onde o `!` fica desligado. O reconhecimento desse pipe como terminal (`msys_terminal` em
   `src/process.c`) e a detecção de colagem nele (`PeekNamedPipe`) **nunca rodaram**; os testes usaram o bash por
   outro caminho.
   - **Teste manual:** abrir o chat no Git Bash com `--shell-escape`. O banner tem de mostrar "Comandos: !comando roda no bash", e `!ls`
     tem de rodar. Depois, colar duas linhas com um `!` na segunda: nada pode rodar.
   - **Se falhar:** o `!` simplesmente não roda (vai como texto ao modelo), sem risco. Basta corrigir a detecção.
   - Um teste automático exigiria abrir o mintty no CI. Avaliar depois do teste manual.

## Ferramentas novas (plano combinado; cada uma medida com perguntas novas)

1. **`calcular`: no `main` por decisão do usuário, mas empatada no teste às cegas com o Qwen 0,5B.** Foram 12 de 40
   contas certas com ela e 11 de 40 sem ela. O modelo escreve a fórmula errada, e o programa calcula exatamente a
   conta errada. Reavaliar com o Phi-4-mini, que passou a ter as ferramentas no chat na v0.5.0
   ([DECISIONS.md](DECISIONS.md), iteração 7).
2. **Ajudante de comandos para bash e PowerShell.** O modelo sugere um comando completo. No Windows o padrão é
   PowerShell; bash onde existir (Linux, macOS, Git Bash, WSL). A execução já existe: o usuário roda a sugestão
   com `!` ([DECISIONS.md](DECISIONS.md), iteração 8), e nada roda sem ele digitar.
   - **Primeiro a hipótese, às cegas.** Antes de construir as conferências e a confirmação, medir num conjunto novo o
     modelo com os 3 exemplos recuperados contra o modelo sem eles, pergunta a pergunta. Sem ganho claro, a ideia cai
     como caiu a calculadora.
   - **Livro de exemplos fora do contexto** (tldr-pages em português, CC BY 4.0, mais receitas de PowerShell). Para
     cada pedido entram só os 3 exemplos mais parecidos, em cerca de 60 tokens, e eles saem do histórico depois.
   - **Primeira palavra restrita** aos comandos dos exemplos.
   - **Conferências antes de mostrar:**
     - marcador que sobrou;
     - arquivos citados que existem ou aparecem no pedido;
     - sintaxe verificada sem executar.

     Se nada passar, a resposta é "não consegui".
   - **Nada roda sem confirmação.** Comandos que apagam, movem ou usam a rede pedem "sim" por extenso e mostram antes
     os arquivos afetados. A função vem desligada por padrão (`--shell`).
   - Medido sem exemplos: o Qwen 0,5B acertou 1 de 9 comandos bash e 1 de 4 PowerShell; com 3 exemplos, 6 de 9. O
     Phi-4-mini acertou de primeira um `Rename-Item` que o Qwen errava.
   - **Primeiro passo feito (iteração 12):** receitas entregues prontas, sem o modelo, para perguntas sobre disco,
     memória, processos, IP, pasta, maiores arquivos e versão do sistema (`src/recipes.c`, `/rodar`). Faltam: medir a
     detecção num conjunto novo de perguntas, executar as receitas de PowerShell no CI do Windows (o teste de
     `tests/shell.test.ts` cobre só a de disco) e, para os pedidos sem receita, a conferência das propriedades do
     `Select-Object` contra uma tabela por cmdlet.
3. **Calendário estendido:** dia da semana de qualquer data, "daqui a N dias" e a diferença entre datas.
4. **`converter`** (unidades) e **`contar`** (letras e palavras) foram implementadas na v0.5.0; falta medi-las num
   conjunto novo de perguntas.

## Rumo ao "llamafile": um executável que já é o modelo

Objetivo: **um único arquivo** (`qwen-pt.exe` / `qwen-pt`) que contém runtime, config, tokenizer e pesos. Basta dar
duplo clique ou executar. O caminho é incremental, e cada etapa entrega valor sozinha.

### Etapas 1 e 2: concluídas na v0.2 (iteração 3)

- **Contêiner v3:** config e tokenizer viajam como blobs `__config__` e `__tokenizer__`, então `--model` sozinho
  basta. Leitores v1 e v2 recusam o v3 já no cabeçalho.
- **Executável autocontido:** `smolmoe-bundle --exe` (ou `make qwen-pt`) anexa o contêiner ao runtime com um trailer
  `SMOEBDL1`. Sem `--model`, o runtime se mapeia e roda. Testado no Windows e no Linux (ASan): o hash dos logits é
  idêntico ao da execução com três arquivos, e a partida é igual ou mais rápida.
- **Chat multi-turno**, que é o que torna o duplo clique útil: o cache KV é reaproveitado entre turnos, com
  `/limpar` e `/sair`. No Windows a entrada é lida em UTF-16 e convertida, para os acentos chegarem intactos.
- **Feito:** fallback para `<nome>.smoe` ao lado do executável quando o conjunto passaria de 4 GiB no Windows.
  `make phi` e `make phi-gui` gravam o runtime sem o modelo e o `.smoe` com o mesmo nome; o programa carrega esse
  vizinho quando não há trailer.
- **Pendente desta trilha:** assinatura de código no CI (Authenticode depois do bundle; no macOS, notarização com o payload numa seção Mach-O).

### Etapa 3: um binário para todos os sistemas (opcional)

O llamafile usa a [Cosmopolitan libc](https://github.com/jart/cosmopolitan) (formato APE): um mesmo arquivo roda em
Windows, Linux, macOS e BSDs, em x86-64 e ARM64. O runtime é C99 com as extensões de compilador isoladas em
`src/compat.h`, e a plataforma fica em poucos arquivos, então a porta para o `cosmocc` continua viável. As duas peças
que exigem cuidado:

- `src/platform.c`: o Cosmopolitan expõe POSIX mesmo no Windows, então o ramo POSIX deve servir quase sem mudança.
- Seleção de kernel em tempo de execução: o binário "fat" x86-64 + ARM64 precisa compilar AVX2 e NEON em fatias
  separadas.

Critério para entrar: a etapa 2 em uso real. Antes disso o Cosmopolitan é complexidade sem demanda comprovada.

### Etapa 4: servidor local compatível com OpenAI

`smolmoe serve --port 8080` com `/v1/chat/completions` (SSE em streaming), uma sessão por conexão, cache KV
reaproveitado entre turnos e multi-turno no template ChatML. É o que torna o executável único útil para outros
programas, como o llamafile faz.

## No navegador (WebAssembly): o que falta

A página funciona e dá os números do nativo (DECISIONS, iteração 10; [WEB.md](WEB.md)). Em aberto:

1. **Publicar: adiado.** Em 2026-11-07 ficou decidido que a página roda localmente por enquanto. Para publicar
   faltam um endereço público com CORS para os pesos (Hugging Face ou Vercel Blob), porque o repositório é privado,
   e a publicação de `build/web`.
2. **Abrir sem os ~20 s do prompt do sistema.** Guardar o cache KV desse prefixo fixo (~10 MB) no IndexedDB, ou fazer o
   prefill enquanto o usuário digita (o item 2 de eficiência vale aqui também).
3. **Leitura do prompt 3,3× mais lenta que a nativa, e 4 threads rendendo só 1,6×.** Medir onde vai o tempo: o produto
   int8 do SIMD128 (extensões de 8 para 16 bits) ou a espera entre threads.
4. **Botão "parar".** O motor já para pelo `sink.stop`, e a janela usa isso (iteração 11). Falta ligá-lo na
   página: uma flag na memória compartilhada que o `sm_send` consulta, e o botão.
5. **Firefox e Safari,** e um teste de ponta a ponta automático num navegador de verdade no CI. Hoje o Chrome foi
   testado à mão, e o motor da página roda no bun pelo mesmo host.
6. **Erro fatal do C** (`die`): hoje encerra o módulo, e a página pede para recarregar. Devolver erros em vez de
   encerrar onde a entrada vem do usuário (um arquivo errado).

## Janela (ImGui): o que falta

A janela funciona no Windows e está no Release desde a v0.4.0 (DECISIONS, iteração 11; [DESKTOP.md](DESKTOP.md)).
Em aberto:

1. **Linux e macOS no Release.** Hoje a janela compila no CI, mas depende da GLFW do sistema. Os caminhos possíveis:
   - empacotar a GLFW estática no binário;
   - no Linux, publicar um binário dinâmico com a lista de pacotes necessários.

   Antes disso, abrir a janela à mão nos dois sistemas.
2. **Testes de ponta a ponta automáticos:** abrir a janela no CI do Windows, mandar teclas e conferir a captura do F12.
3. **Mouse, Ctrl+N e mudança de DPI** testados à mão (a primeira rodada foi com a tela bloqueada).
4. **Salvar e reabrir conversas,** e escolher outro modelo sem fechar a janela.
5. **Abrir mais rápido:** o mesmo cache do prompt do sistema que a página precisa (item 2 da página).

## Capacidade de modelo

Feito: **Phi-4-mini** (iteração 6), **Gemma 3 1B** (runtime, tokenizer, conversor e uso pelo chat; conferido com
os pesos locais) e o **conversor em TypeScript** para Qwen2, Phi-3 e Gemma 3. Falta portar o do TinyStories
(`tools/import_llama2c.py`).

1. **Gemma 3 270M.** O suporte à arquitetura foi implementado junto com o 1B; falta validar a conversão e o uso
   ponta a ponta dos pesos 270M. O comando de download disponível hoje busca o checkpoint 1B.
2. **Um MoE treinado de verdade.** O candidato mais leve é o Granite 3.1 1B-A400M (IBM, Apache-2.0: 32 experts, 8
   ativos, cerca de 400M parâmetros ativos). Também OLMoE-1B-7B. Exigem roteamento softmax (hoje é só sigmoide),
   fatores de escala e tokenizer próprio. Sem esse item, o "MoE" do nome continua sem prova.
3. **Importador de GGUF** (o formato do llama.cpp). O Q8 de lá é quase o nosso (escala em 16 bits em vez de 32, sem
   perda) e o arquivo traz tokenizer e template. Abre milhares de modelos já publicados, para as arquiteturas que o
   motor já implementa.
4. **Qwen2.5-1.5B e Coder-1.5B.** O conversor só precisa liberar o tamanho, porque a arquitetura é a mesma. Com Q5, o
   1,5B cabe em ~1,05 GB.
5. **Phi-4-mini com contexto acima de 4096**, com os fatores longos do "longrope".

## Operação

- Releases no CI: feitas desde a v0.3.0 (Windows x64, Linux x64 e ARM64, macOS universal, com SHA-256). Sem
  assinatura digital, por decisão; assinar (Apple e Authenticode) fica para quando o projeto for público.
- Testes de regressão de qualidade no CI usando o TinyStories (27 MB, cabe no cache do CI).
