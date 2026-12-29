# Baseline de inferência

Base congelada em `7f72c845a5ba043d2db3cf60de0685808453882e`. Primeiro foram executados `make -j8 all` e `make -j8 test` no macOS. Os testes C passaram e Bun registrou **852 testes aprovados, 103 pulados e zero falhas**. Entre os pulados estão testes de Windows, WASM ou pesos e checkpoints de conversão ausentes naquele checkout. As amostras de desempenho foram produzidas executando binários compilados a partir desse mesmo commit, preservados separadamente das compilações de desenvolvimento.

## Qwen em uma CPU lógica

Host MacBookPro18,3, Apple M1 Pro e 16 GiB. Ambiente medido Linux ARM64 em uma VM do Podman, com rede desligada, memória do contêiner limitada a 8 GiB e afinidade verificada na CPU 0 em **20/20 amostras**. Zig 0.13.0 como driver Clang para `aarch64-linux-musl`, `-O3 -ffp-contract=off -fno-fast-math -static`. Backend NEON dot-product, uma thread, contexto 2048, lote 32, greedy, seed 1. Foram cinco repetições por modelo e estado de cache, depois da preparação excluída do resumo. A ordem frio/quente e a ordem dos modelos foram alternadas. Frio aqui significa **cache KV desabilitado**. A temperatura do cache de páginas do SO é desconhecida.

| Qwen2.5 Q8 | Cache do sistema | TTFT p50 / p95 (s) | Prefill p50 (tok/s) | Decode p50 (tok/s) | Peak RSS |
|---|---|---:|---:|---:|---:|
| 0,5B | Desligado | 6,893 / 7,500 | 12,80 | 30,48 | 544 MiB |
| 0,5B | Hit | 4,841 / 5,133 | — | 30,74 | 544 MiB |
| 1,5B | Desligado | 25,359 / 27,076 | 3,50 | 10,35 | 1.675 MiB |
| 1,5B | Hit | 17,156 / 19,162 | — | 9,68 | 1.675 MiB |

TTFT para a tabela é tempo do processo até o primeiro byte lido pelo coletor. O p95 do coletor usa interpolação e tem baixa resolução com cinco amostras. Os 84 tokens de prompt produziram 24 tokens em todas as amostras. Por modelo, as respostas greedy foram idênticas entre os dois estados. Os pesos mapeados somaram 556.039.464 e 1.737.169.992 bytes. A KV f32 de 2048 posições ocupou 48 e 112 MiB. A CLI nativa de referência, antes de anexar qualquer peso, tinha 851.704 bytes. A velocidade da VM não é comparável diretamente à velocidade nativa.

Para reproduzir, use um checkout do commit acima com os pesos Q8 convertidos e o Bun disponíveis no Linux. A imagem de execução usada foi `docker.io/library/python:3.12-slim`, ID `f5ebb705d755eab74aae1a83976d33fba8d116e3019f21d3b96c8bf6f5331c8c`. Monte o checkout em `/work` e o Bun para ARM64 em `/usr/local/bin/bun`. Use `--network none --cpuset-cpus 0 --memory 8g` no Podman. O Zig roda na máquina de build.

```sh
make BUILD=build/reference CC="zig cc -target aarch64-linux-musl" LDFLAGS=-static \
  build/reference/smolmoe
printf '%s\n' 'Responda em português do Brasil. Seja direto e preserve a informação verificável.' > build/reference/sistema.txt
bun scripts/distillation/benchmark.ts --rapido --rodadas 5 --cpu 0 --tokens 24 \
  --binario build/reference/smolmoe --sistema build/reference/sistema.txt --saida build/reference/medicao \
  --modelo qwen-05=models/qwen2.5-0.5b-instruct --modelo qwen-15=models/qwen2.5-1.5b-instruct
```

Resultados brutos locais em `build/nextgen-baseline/benchmark/amostras.jsonl`, com hashes do binário, dos modelos, do sistema e dos prompts no resumo. A qualidade de referência anterior está em [DISTILLATION-RESULTS.md](DISTILLATION-RESULTS.md). Essa tabela mede desempenho e determinismo no mesmo prompt.

## Comprimento do prefixo no macOS

Qwen 0,5B Q8, Apple Clang 21.0.0, flags determinísticas acima sem `-static`, uma thread sem fixação de afinidade. Prefixo sintético de comprimento verificado no cabeçalho da cache, com três pares por comprimento. O cache foi preenchido antes de cada grupo, e todos os pares emitiram a mesma resposta. TTFT vem da instrumentação da própria CLI.

| Tokens de prefixo | Desligado (s) | Hit (s) | Redução mediana |
|---:|---:|---:|---:|
| 128 | 1,497 | 0,326 | 78,2% |
| 256 | 2,898 | 0,350 | 87,9% |
| 512 | 6,173 | 0,423 | 93,1% |
| 1024 | 14,677 | 0,577 | 96,1% |
| 1536 | 25,680 | 0,729 | 97,2% |

A meta de 50% foi atingida por uma capacidade já existente e nos cinco comprimentos testados. Os resultados são de prefixos repetidos exatamente e excluem o primeiro preenchimento. O script `scripts/bench-prefix.py` reproduz a matriz com o binário de referência ou com a versão atual. Resultados brutos desta rodada em `build/nextgen-baseline/prefix-matrix.jsonl`.

```sh
python3 scripts/bench-prefix.py --binary build/nextgen-baseline/smolmoe-macos --out build/prefix-repeat
```
