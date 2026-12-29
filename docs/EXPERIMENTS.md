# Experimentos de inferência

Esta rodada usa [BASELINE.md](BASELINE.md) como controle. Os artefatos brutos são locais em `build/nextgen-baseline/` e `build/nextgen-work/`. A revisão de métodos e a relação com a literatura estão em [RESEARCH.md](RESEARCH.md).

## Benchmarks e telemetria

```sh
make validate
make bench
make -s bench-json BENCH_ARGS='--scenario chat --runs 10 --tokens 64 --csv build/bench.csv' > build/bench.json
make profile BENCH_ARGS='--scenario leitura --scenario chat --runs 5 --save build/profile.json'
bun scripts/bench.ts --binary build/smolmoe --ab build/nextgen-baseline/smolmoe-macos \
  --threads 1 --context 2048 --scenario chat --tokens 24 --runs 10 --no-profile --json
```

`bench-json` mede sem instrumentação de forward. `profile` adiciona o tempo por operação e camada e, em geração de um turno, registra os intervalos entre passos de emissão. O primeiro token é medido separadamente pelo TTFT. Um passo cujo token termina no meio de um caractere pode deixar bytes no buffer de saída. Por isso esses intervalos não medem o tempo de chegada de cada caractere visível. Para latência do usuário final, use também `wall_seconds` e `first_visible_seconds` quando disponíveis.

JSON e CSV incluem amostras, identificação do binário, configuração e métricas disponíveis. JSON também inclui mediana, P95 por posto e desvio absoluto mediano. A faixa binomial da mediana só é calculada quando há repetições suficientes. Ela pressupõe amostras independentes e tem caráter exploratório em sequências suscetíveis a calor, turbo e ruído do SO. Os intervalos individuais de token estão agregados sem faixa de confiança. Use A/B alternado e compare a saída greedy em ambos os lados.

`io_read_bytes` é o contador de leitura atribuído ao processo pelo kernel Linux. Com mmap, ele pode ficar em zero quando os pesos já estão em cache ou quando I/O do host não é atribuído à tarefa. Ele não mede bytes lógicos tocados. macOS e Windows exportam `null` nesse campo. Em POSIX, faults menores e maiores vêm de `getrusage`. Windows exporta o total quando disponível. Para cold start de armazenamento, controle o page cache em um host dedicado e documente o procedimento. No benchmark, `conversa-fria` começa com a cache do sistema vazia e `conversa` a reutiliza. Prefill tok/s é omitido do resumo dos hits porque esses tokens foram recuperados. Uma amostra Linux ARM64 registrou 12.713 faults menores, 10 maiores e 0 bytes atribuídos ao processo com os pesos já acessíveis. [Contadores do Linux](https://www.kernel.org/doc/html/latest/filesystems/proc.html#proc-pid-io) · [getrusage](https://man7.org/linux/man-pages/man2/getrusage.2.html) · [Contadores do Windows](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters)

O perfil Linux ARM64 do Qwen 0,5B, com prompt de 98 tokens e geração de 13 tokens, registrou 4,79 s em `ffn_up` e 2,41 s em `ffn_down`. São cerca de 83% da soma dos tempos de operações nessa amostra. O perfil mistura prefill e decode. Perfis separados com prompts longos e saída mínima, e prompts curtos com saída longa, vêm antes de escolher um novo kernel GEMV ou GEMM. O ganho de uma nova aritmética SIMD ainda não foi demonstrado.

Em modelos MoE, `--profile` inclui `routed_expert_activations[layer][expert]`. A contagem é feita após seleção e agrupamento e exclui os experts compartilhados. `expert_calls` continua incluindo ambos. Compare as contagens e hashes com diferentes lotes e threads antes de testar políticas de cache ou prefetch.

No Granite 3.1 1B A400M local, a matriz real teve 24 camadas e 32 experts por camada. Foram 118 tokens processados e 22.656 ativações, com exatamente oito seleções por token em cada camada. A execução registrou 1.501.779.368 bytes mapeados e 208.374.191 bytes de pico na arena sob o teto combinado de 3 GiB. O perfil sintético também verificou paridade de contagens e logits ao variar lote e threads.

`--memory-budget 6G` impõe um teto ao arquivo do modelo mapeado mais a arena rastreada. O limite de heap efetivo é o menor entre o orçamento restante e o teto anterior de heap. `mapped_file_bytes` inclui o arquivo inteiro, inclusive a parte executável de um bundle. `mapped_bytes` mantém o tamanho do checkpoint. RSS também inclui outros recursos do processo e mede páginas residentes. Para limitar o processo inteiro, use o mecanismo do SO.

## Cache exato

```sh
make manuais-rfc
printf '/sair\n' | build/smolmoe qwen --interactive --no-tools --no-book \
  --system "$(cat manual.txt)" --prefix-cache build/manual.kv
build/smolmoe --inspect-prefix-cache build/manual.kv
build/smolmoe qwen --threads 1 --context 2048 --no-tools --no-book \
  --system "$(cat manual.txt)" --prefix-cache build/manual.kv --manuais manuais/rfc.smman
python3 scripts/bench-prefix.py --out build/prefix-measured
```

O exemplo usa `manual.txt` como texto de sistema fixo e o catálogo RFC como conhecimento recuperado por pergunta. Mantenha o prefixo em texto curto o suficiente para o contexto. Um arquivo nomeado é descartável e pode ser removido individualmente. O inspetor só verifica estrutura, tamanho e checksum de payload do formato nativo `SMKVPRE1`. A verificação contra pesos, configuração, tokens e logits é feita ao carregar o cache com o modelo. O formato nomeado existente combina assinatura de configuração e amostra de pesos com verificação dos logits. O cache automático `SMKVC2` usa outra identidade. Uma prova de identidade integral para todos os arquivos nomeados e uma abstração de sessões arbitrárias seguem pendentes.

## JSON restrito

```sh
build/smolmoe qwen --chat --json --threads 1 --context 2048 --tokens 64 \
  --prompt 'Retorne o objeto JSON {"nome":"Ana","idade":30}.'
```

O reconhecedor C99 aceita um único valor JSON com até 64 contêineres abertos. Inclui objetos, arrays, strings, números, booleanos e null. Os bytes UTF-8 crus são validados, mesmo entre peças. Escapes `\uXXXX` obedecem à sintaxe JSON e podem usar surrogates sem pares. A máscara cobre os bytes inteiros de cada peça e veta tokens de controle. EOS só é permitido num estado completo. O cache retém até oito máscaras por estado integral em FIFO, com armazenamento reservado no início e sem alocação no loop.

A saída padrão contém o texto gerado. O JSON de estatísticas contém `json_complete` e `stop_reason` (`eos`, `token_limit` ou `impossible`). Um documento completo pode terminar exatamente no limite. Saída parcial é sinalizada por status 2 e não deve ser aceita como documento final. Uma configuração incompatível retorna erro de uso. A ferramenta só se aplica a um turno da CLI, com ou sem template `--chat`.

A suíte compara o reconhecedor com `JSON.parse` e `TextDecoder` fatal em 12.500 entradas geradas, truncadas e mutadas, mais casos selecionados de fronteira. Ela também verifica máscara, conclusão, limite e rejeição de opções incompatíveis no runtime. A sintaxe restringe o formato. Avalie os dados e as instruções da resposta com um conjunto semântico separado.

### Objetos com JSON Schema

`--schema FILE` aplica a máscara durante a geração de um turno. Para descrever um alerta simples, grave este arquivo:

```json
{
  "type": "object",
  "properties": {
    "servico": { "type": "string" },
    "estado": { "enum": ["up", "down"] },
    "tentativas": { "type": "integer" }
  },
  "required": ["servico", "estado", "tentativas"],
  "additionalProperties": false
}
```

```sh
build/smolmoe qwen --chat --schema alerta.json --threads 1 --context 2048 --tokens 64 \
  --prompt 'Registre em JSON que o nginx está indisponível após três tentativas.'
```

O perfil aceita um objeto plano fechado com `type`, `properties`, `additionalProperties: false` e `required` opcional. Os campos podem sair em qualquer ordem. As propriedades aceitam `string`, `integer`, `number`, `boolean` e `null` ou `enum` de strings. O arquivo usa UTF-8 literal, sem escapes. Valores livres `string` gerados aceitam os escapes do JSON. O tipo `integer` usa apenas dígitos e sinal opcional, sem fração ou expoente. Essa é uma restrição lexical do perfil, pois JSON Schema também admite grafias como `1.0` para inteiros. O arquivo pode ter até 16 KiB, 16 propriedades com chaves de até 64 bytes e 32 entradas por `enum`, de até 128 bytes cada. Keywords fora do perfil, como `$schema` e regras de objetos aninhados, são rejeitadas. [JSON Schema 2020-12](https://json-schema.org/draft/2020-12/json-schema-validation)

A conclusão exige todas as chaves obrigatórias e o fechamento do objeto. A CLI usa o arquivo para restringir os tokens. Descreva a tarefa e o significado dos campos no prompt. O status 2 indica que o texto emitido é parcial. O status 1 indica falha de configuração ou execução. Conformidade estrutural e acerto dos valores continuam sendo medidas distintas.

No M1 Pro, com uma thread, contexto 2048, lote 32 e seed 1, cada modelo respondeu a seis pedidos. `jsonschema` 4.23.0, com o validador Draft 2020-12, verificou as respostas. O teste também comparou os valores com os esperados. Ambos os modos terminaram as seis respostas por modelo. As doze saídas sob `--schema` passaram nos dois critérios.

| Qwen2.5 Q8 | Conformes com `--json` | Conformes com `--schema` | Decode no alerta, JSON → schema | TTFT no alerta, JSON → schema |
|---|---:|---:|---:|---:|
| 0,5B | 4/6 | 6/6 | 52,88 → 48,02 tok/s | 1,119 → 1,128 s |
| 1,5B | 5/6 | 6/6 | 19,02 → 18,48 tok/s | 4,130 → 4,116 s |

Os tempos são medianas de cinco pares alternados por modelo para o exemplo do alerta. Cada par usou o mesmo binário, prompt e número de tokens gerados. O custo do schema inclui a avaliação dos candidatos conforme o estado do objeto. Essa amostra pequena informa o compromisso entre formato e tempo para os dois modelos.

Os testes do repositório cobrem 10.240 entradas geradas, além dos testes de sintaxe, máscara, entrada da CLI e checkpoint. Um ensaio adicional confrontou 18.000 entradas de dois schemas com o validador Draft 2020-12 e a grafia de inteiros deste perfil. Os resultados ficaram sem divergências. Artefatos locais em `build/schema-phase/`, incluindo `evaluate.py`, `paired.jsonl`, `check.py` e `differential-final.log`. Para repetir os testes integrados do reconhecedor e da máscara:

```sh
make build/smolmoe build/test-json
bun test tests/json.test.ts tests/json-schema.test.ts
```

Os 22 testes dessas duas suítes também passaram sob AddressSanitizer e UndefinedBehaviorSanitizer. O alerta executou em macOS ARM64, Linux ARM64 e WASI. Windows x86-64 e Android ARM64 (API 28) foram verificados por compilação cruzada.

### Filtragem pelo primeiro byte da máscara

Na inicialização, o runtime registra o primeiro byte decodificado de cada token admissível. Ao construir uma máscara, o estado atual do parser testa os 256 bytes possíveis. O runtime só decodifica e testa a peça inteira quando o primeiro byte pode continuar a saída. EOS ainda depende de conclusão, e as máscaras continuam a incluir todas as regras do parser. O índice acrescenta um byte de heap rastreado por entrada do vocabulário, sem alocações na geração.

A campanha usa 330 casos de schema e 250 de JSON com fixtures, 160 checagens de orçamento, 160 comparações determinísticas entre kernels escalar e nativo para um MoE sintético, 80 gerações com os dois Qwen2.5 Q8 e 20 consultas com e sem cache de prefixo. Nas saídas completas, o harness usa o parser JSON do Python e o validador Draft 2020-12. Acerto dos valores e conclusão são contados à parte. Para os pares A/B, os dois executáveis usam o mesmo prompt, configuração, seed e limite, com uma passagem de aquecimento por modelo e por binário. Todos os modelos treinados usam uma thread, contexto 2048 e lote 32. Os processos são novos e o cache de páginas do sistema operacional é compartilhado.

A campanha encerrou com **1.000 de 1.000 casos aprovados**. Com pesos treinados, `--schema` concluiu e acertou 60 de 60 casos. `--json` concluiu 20 de 20, dos quais 17 obedeceram ao schema e continham os valores esperados. São grupos de tamanhos diferentes, com variações de seis tarefas. Os checkpoints sintéticos incluem limites de tokens deliberadamente curtos. Seus 195 documentos concluídos passaram na validação independente.

| Modelo Qwen2.5 Q8 | Pares A/B | Decode mediano, antes → depois | Ganho mediano por par (IC 95%) | TTFT P95, antes → depois | Pico RSS P95, depois |
|---|---:|---:|---:|---:|---:|
| 0,5B | 12 | 41,76 → 46,76 tok/s | +11,2% (9,0% a 14,2%) | 1,50 → 1,52 s | 548 MiB |
| 1,5B | 12 | 18,56 → 19,05 tok/s | +2,6% (1,5% a 3,4%) | 4,79 → 4,96 s | 1.681 MiB |

Os 24 pares produziram saídas idênticas. Os intervalos são de bootstrap sobre as razões por par, com 4.000 reamostragens. O IC 95% da razão pareada de TTFT inclui 1 nos dois modelos. O custo medido de heap foi 151.936 bytes (148,4 KiB) por sessão em ambos. O ensaio rodou no M1 Pro com Apple Clang 21 e `-O3`.

No ensaio isolado do tokenizador Qwen (151.936 tokens), foram comparados byte a byte 35.097.216 bytes de máscaras, em 231 estados, sem divergência. Em oito pares por modo após aquecimento, o tempo mediano para gerar e acessar a sequência de máscaras caiu de 333,2 ms para 90,2 ms com schema e de 149,6 ms para 68,0 ms com JSON livre. O ensaio também conferiu as máscaras de um tokenizador sintético de 260 entradas. O driver `mask-bench.c`, o script `mask-study.py` e as medições de cada repetição em `mask-summary.json` estão no diretório da campanha.

Em três pares adicionais com `--profile` no alerta, a mediana do intervalo entre tokens caiu de 20,85 para 17,98 ms no 0,5B e de 54,30 para 51,49 ms no 1,5B. Os P95 ficaram em 26,59 → 26,67 ms e 60,17 → 59,93 ms. Após a mudança, as projeções e a ativação do FFN representaram 77% e 83%, respectivamente, do tempo das fases medidas de forward. Esse perfil inclui prefill e decode e está em `profile.jsonl` e `profile-summary.json`.

Nas consultas de prefixo, o TTFT mediano caiu de 1,611 s para 0,333 s com 128 tokens e de 3,027 s para 0,365 s com 256 tokens. Cada comprimento teve cinco consultas por modo. As 20 respostas foram iguais às dos respectivos preparos de cache.

Na regressão final, `make validate` registrou 885 testes aprovados, 96 pulados e zero falhas. As duas suítes de JSON passaram novamente sob ASan e UBSan (22 testes). O alerta com o Qwen 0,5B também produziu a mesma saída nas execuções Linux ARM64 e WASI.

Os artefatos locais estão em `build/perf-1000/`. `cases.csv` e `cases.jsonl` contêm os casos e seus estados. `paired.jsonl` contém os 24 pares com os dois executáveis. `summary.json` inclui mediana, P95, desvio absoluto mediano, intervalos e hashes dos executáveis. O harness local usa Python 3.12, `jsonschema` 4.23.0 e fixtures geradas com Bun em `fixture.ts`. Para repetir neste checkout com os dois binários congelados, execute `bun build/perf-1000/fixture.ts` e `build/schema-phase/venv/bin/python build/perf-1000/campaign.py`.

### Resultados de geração em CPU

Ambiente nativo macOS no M1 Pro, uma thread, lote 32, contexto 2048, greedy, sem perfil de forward. Cinco pares A/B por pergunta alternaram um binário com uma máscara e outro com oito. As saídas foram iguais em todos os pares. O heap rastreado aumentou em 1.063.552 bytes no Qwen 0,5B. O ganho observado vale para o caminho JSON e para estas duas perguntas.

| Pergunta | Decode com uma máscara | Decode com oito máscaras | Hits / construções com oito |
|---|---:|---:|---:|
| Capitais | 50,61 tok/s | 53,67 tok/s | 41 / 12 |
| Objeto de metadados | 51,03 tok/s | 52,56 tok/s | 15 / 8 |

Na amostra semântica de seis perguntas por modelo, o 0,5B concluiu 6/6 e acertou conteúdo e estrutura em 4/6. O 1,5B concluiu 6/6 e acertou 5/6. Ambos retornaram um objeto em vez da lista pedida no teste de capitais. O 0,5B também respondeu Lyon e errou a pergunta de porcentagem. Todos os documentos concluídos nessa amostra passaram no parser independente. A amostra é pequena e sem intervalo para estimar qualidade geral. Consulte `build/nextgen-work/json-quality.jsonl` e `build/nextgen-work/json-ab.jsonl` para os resultados por execução.

Sem ativar JSON ou instrumentação, um A/B nativo do Qwen 0,5B com cinco pares manteve o hash da resposta. Prefill passou de 107,04 para 107,56 tok/s, decode de 55,44 para 55,53 tok/s e TTFT de 1,282 para 1,278 s. Esses deltas ficaram abaixo da tolerância exploratória de 5%.

## Capacidade KV e ponto de controle de quantização

O Qwen 0,5B abriu e gerou dois tokens nos sete contextos configurados entre 512 e 32768, em f32 e f16, com `--memory-mib 1024 --memory-budget 2G`. Em 32768 posições, f32 reservou 768 MiB de KV e f16 reservou 384 MiB. Os prompts eram curtos. Alocação de capacidade e avaliação com contexto ocupado são experimentos diferentes. As 14 amostras estão em `build/nextgen-work/kv-capacity.jsonl`.

Em um trecho fixo do corpus de teste em português, com 88 alvos na avaliação teacher-forced, Q8 ocupou 556.039.464 bytes e teve perplexidade 15,51. A conversão Q5 existente ocupou 339.931.840 bytes, redução de 38,9%, com perplexidade 14,56 no mesmo trecho. Essa sondagem de um texto não demonstra preservação de qualidade em domínio. A calibração AWQ, a sensibilidade por camada e a meta de diferença de acertos de um ponto percentual requerem conjuntos separados e completos. As amostras estão em `build/nextgen-work/quantization-probe.jsonl`.

## Pré-condição para especulação

Os tokenizers locais dos Qwen2.5 0,5B e 1,5B têm o mesmo SHA-256 (`12512c1c37f89ca0e9341a19ee8cba3c23b81c33678fcdff9b8aa0720bc4edac`), vocabulário 151.936, BOS 256 e EOS 257. Isso estabelece paridade do tokenizer para estes dois artefatos. Aceitação de propostas, rollback de KV, preservação da distribuição e velocidade ainda precisam de implementação e avaliação.

## Protótipo W4/A8 por lookup

```sh
make -s bench-lut > build/lut-q4.json
build/lut-q4 --quick --shape 4864 896
```

O experimento independente em `bench/lut_q4.c` compara desempacotamento escalar com uma representação em planos de bits e uma tabela de 16 somas por quatro ativações. Usa pesos sintéticos W4, ativações A8, quatro vetores por dimensão e nove amostras por fase. A soma inteira bateu exatamente com a referência nas três dimensões, em ambas as plataformas. Os acumuladores e a alocação têm limites verificados.

| Ambiente e compilador | Dimensões | Nibbles (μs) | LUT + tabela (μs) | Fator de velocidade |
|---|---|---:|---:|---:|
| M1 Pro nativo, Apple Clang 21 | 4864 × 896 | 1.372,3 | 2.220,5 | 0,618× |
| M1 Pro nativo, Apple Clang 21 | 896 × 4864 | 1.360,9 | 2.349,3 | 0,579× |
| M1 Pro nativo, Apple Clang 21 | 8960 × 1536 | 4.321,6 | 7.230,1 | 0,598× |
| Linux x86_64 emulado, GCC 12 | 4864 × 896 | 2.409,1 | 1.292,9 | 1,863× |
| Linux x86_64 emulado, GCC 12 | 896 × 4864 | 2.389,9 | 1.283,0 | 1,863× |
| Linux x86_64 emulado, GCC 12 | 8960 × 1536 | 7.593,1 | 4.066,6 | 1,867× |

O tempo de packing é separado. Para os planos de bits, variou de 3,0 a 9,6 ms no macOS e de 4,0 a 12,7 ms no Linux emulado. O benchmark mede tempo de CPU, com autovetorização desativada e sem contador disponível para L1/L2. O resultado do x86 emulado é uma hipótese para reproduzir em hardware x86. A versão do runtime continua despachando os kernels existentes. Resultados em `build/nextgen-work/lut-macos.json` e `build/nextgen-work/lut-linux-x86.json`.

## Verificação de plataformas

- **macOS ARM64:** build da CLI e da GUI, suíte `make validate` com 873 aprovados, 96 pulados e zero falhas, além dos testes C. ASan/UBSan passaram nos dez testes da geração JSON. O A/B final da CLI manteve a resposta idêntica e registrou 107,79 → 107,73 tok/s no prefill e 55,69 → 55,81 tok/s no decode, dentro da variação observada.
- **Linux ARM64:** execução offline em contêiner com 8 GiB e afinidade de uma CPU lógica. O Qwen completou a resposta JSON de teste usando o orçamento combinado.
- **Linux x86_64 emulado:** GCC 12 com `-Wno-error=format-truncation` devido a um aviso preexistente em `tools.c`. A CLI usou AVX2, concluiu o JSON de teste e os testes de kernels passaram.
- **WASI:** build escalar, SIMD128 e com threads. A suíte conferiu paridade de logits em TinyStories e Qwen e paridade de chat no módulo com threads.
- **Windows x86_64 e Android ARM64:** compilação cruzada com MinGW-w64 e NDK 28.2, respectivamente. A CLI Android usou API 28, nível em que Bionic oferece as funções `posix_spawn` usadas pelo código existente. Estas duas verificações foram de compilação e linkedição.
