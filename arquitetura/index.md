# Arquitetura

Acompanhe o fluxo de inferência em CPU e compare as medições de tempo até o primeiro token, velocidade e memória.

## Da entrada ao próximo token

1. O programa localiza os pesos no executável, em um arquivo .smoe ou na pasta indicada. O carregador valida as dimensões e os limites dos tensores.
2. O tokenizer transforma a entrada em IDs. No chat, o motor aplica o formato de conversa do modelo.
3. Na etapa de **prefill**, a CPU processa os tokens do prompt em lotes e preenche o cache de chaves e valores (KV).
4. No **decode**, o modelo calcula os logits do próximo token. O amostrador escolhe um ID e o tokenizer devolve texto à interface.

A [especificação do formato](https://smolmoe-c99.aldeia-viva.com.br/formato/) descreve a ordem das operações e os pesos. Veja também [engine.c](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/src/engine.c), [model.c](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/src/model.c) e [sampler.c](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/src/sampler.c).

## Desempenho em CPU

| Métrica (i7-10610U, Qwen2.5-0.5B Q8, prompt de 88 tokens) | v0.1 | **Atual** |
|---|---:|---:|
| Tempo até o primeiro token (TTFT) | 29,0 s | **1,3 s** |
| Velocidade de leitura (Prefill) | 3,0 tok/s | **67–71 tok/s** |
| Velocidade de escrita (Decode) | 2,0 tok/s | **22–26 tok/s** |
| Consumo de heap (além dos pesos via `mmap`) | 1024 MiB | **22 MiB** |
| Perplexidade (texto PT-BR, 164 tokens) | 5,2750 | **5,2774 (+0,05%)** |

A tabela acima registra medições anteriores; ela não traz abertura a frio nem pico de RSS, e não registra todas as condições de cada número.

## Próximos critérios de entrega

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

## Memória e cálculo

1. **Pesos mapeados direto do disco (`mmap` / `MapViewOfFile`):** sem cópia em RAM e sem cache duplicado.
2. **Produto escalar inteiro exato (Q8/Q5):** ativações quantizadas em blocos de 32 valores e acumulação float em ordem fixa de 8 lanes — reproduzida bit a bit nos kernels escalar, `AVX2`, `NEON` e `SIMD128`.
3. **Prefill em lote e Threadpool estático:** processa múltiplos tokens por leitura de linha de peso e particiona o trabalho de forma determinística entre os núcleos físicos.
4. **Validação na carga:** shapes, escalas e extents do `.smoe` são conferidos na abertura. O alinhamento do offset de cada tensor não é exigido: as leituras aceitam endereço sem alinhamento. Cada saída de produto matriz-vetor ainda passa por `isfinite`, para recusar um checkpoint fora da faixa numérica.



[Documentação](https://smolmoe-c99.aldeia-viva.com.br/arquitetura/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/README.md)
