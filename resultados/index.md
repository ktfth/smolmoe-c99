# Resultados

Acompanhe as medições disponíveis e as limitações dos experimentos de destilação.

> **Desenvolvimento e pesquisa** · Esta página acompanha a branch main e pode incluir recursos posteriores à v0.6.0. [Como compilar](https://smolmoe-c99.aldeia-viva.com.br/compilacao/)

## Evidência disponível

A pergunta de qualidade da destilação ainda está em aberto. Os resultados históricos abaixo medem referências originais. Os testes com modelos pequenos verificam a implementação e não estimam ganhos em manutenção.

| Tipo | Execução | Evidência |
|---|---|---|
| Teste sintético e regressão da base | Fixture offline, configurações e avaliador histórico | 102 testes passaram antes das alterações |
| Suíte C e Bun | `make BUILD=build/distillation-cli TEST_TIMEOUT_MS=600000 test` com as duas origens Qwen presentes | 667 testes Bun passaram, 57 pulados e nenhuma falha. Os testes C e C++ chamados pelo Makefile também passaram |
| Conversão oficial local | Testes de Qwen 0,5B e 1,5B, incluindo passes pelo runtime | O 0,5B reproduziu o golden byte a byte. O 1,5B foi convertido da revisão fixada e passou a leitura em português do teste oficial |
| Inventário local | Apple M1 Pro, macOS arm64, 8 CPUs lógicas, 16 GiB de RAM | Bun 1.4.5, Python 3.12.16 e PyTorch 2.7.1 no ambiente isolado. MPS executou uma operação de gradiente com resultado esperado. Isso não dimensiona treino Qwen |
| Auditoria de tokenizer HF | Ambos os checkpoints com revisões fixadas | 151.665 IDs semânticos idênticos de 151.936 linhas. O treino usa 151.644 IDs de saída válidos, incluindo EOS 151645. O padding é 151643. A configuração HF de geração declara ambos como IDs de parada |
| Comparação ChatML HF | Frase curta de calibração, com e sem instrução de sistema | Os templates têm instruções de sistema padrão diferentes. Com sistema explícito e sem ferramentas, a amostra apresentou IDs idênticos. O protocolo usa sistema explícito |
| Conversão experimental local | Checkpoint 0,5B intacto pelo comando `qwen2-custom` | SMOE byte a byte igual ao oficial. A proveniência declara origem local e guarda os hashes das entradas e saídas |
| Teste sintético do fluxo de treino | Um passo D1 em modelo aleatório minúsculo, exportação BF16, conversão Q8 e 4 tokens gerados em C99 | Fluxo executado. Sem medida de acerto |
| Testes finais da trilha | Pesquisa Python e seleção Bun do conversor e avaliador | 58 testes Python e 113 Bun passaram. Cobrem os quatro braços, poda/recuperação, retomada, suporte de saída e coleta pareada |

O 0,5B Q8 local tem 556.039.464 bytes. O Q5 derivado tem 339.931.840 bytes, redução de 38,9%. O 1,5B Q8 convertido tem 1.737.169.992 bytes. Isso mede tamanho de arquivo. RSS, decode e latência vêm da execução na CLI.

## Verificação da exportação

O mapeamento HF → QBP é igual nos dois modelos oficiais. Os QBP gerados pela auditoria conferiram byte a byte com os consumidos pela CLI. Na primeira auditoria numérica, a referência emulava pesos e ativações Q8 via dequantização seguida de GEMM float. Os IDs e checagens de greedy passaram, mas a comparação numérica excedeu o limite de 0,05 em ambas as execuções.

| Execução | Posições | Erro máximo emulado × C99 | KL máxima emulado × C99 | Argmax igual |
|---|---:|---:|---:|---:|
| Fixture sintética padrão | 266 | 0,08368 | < 9 × 10⁻¹³ | 100% |
| 0,5B oficial | 98 | 1,93826 | 0,44934 | 94,9% |

Com uma segunda referência emulando também os produtos inteiros em grupos de quatro e a acumulação por blocos Q8, a fixture manteve erro máximo de 0,08368. No 0,5B, o erro máximo ficou em 1,74349, KL máxima 0,05256 e argmax igual em 94 de 98 posições. A implementação independente reproduz a redução das operações lineares. RoPE, normalização e atenção seguem implementados pelo HF. A auditoria não isolou qual operação explica o residual.

No 0,5B intacto, a KL máxima contra o C99 foi 0,25171, acima de 0,05. Só a quantização dos pesos na referência independente produziu KL máxima de 0,22493 em relação ao intacto. Os limites pré-fixados foram mantidos. Os relatórios brutos estão em `build/distillation/parity-{fixture,0.5b}{,-integer}.json`. Uma verificação auxiliar confrontou 628 linhas Q8 e vetores FP32 do artefato com a referência independente a partir dos pesos HF, incluindo embeddings e permutações Q/K. As 628 amostras coincidiram byte a byte, com seed 42. O arquivo Q8 também é igual ao golden oficial, portanto a divergência de logits foi observada no controle oficial.

## Dúvidas históricas

Os dois totais documentados foram reproduzidos localmente. Cada taxa usa a rubrica histórica congelada, com as 90 dúvidas e contexto de 4096.

| Referência Q8 | Acertos | Taxa | IC Wilson 95% |
|---|---:|---:|---:|
| Estudante original 0,5B | 9/90 | 10,0% | 5,4–17,9% |
| Professor original 1,5B | 35/90 | 38,9% | 29,5–49,2% |

O professor teve 27 correções, 1 quebra e 62 empates em relação ao estudante, com p bilateral exato de 2,16 × 10⁻⁷. A diferença foi de 26 acertos, ou 28,9 pontos percentuais. O resumo pareado está em `build/distillation/historico-pareado.log`. A fração recuperada pelo estudante destilado permanece sem estimativa porque não houve candidato.

As somas de latência por item foram 445 s para o estudante e 568 s para o professor, com execuções sobrepostas e carga concorrente no host. A tabela de desempenho usa medições próprias.

## Referências em uma CPU lógica

Medição de triagem em Linux ARM64 no Podman local, em uma VM do M1 Pro. A CLI rodou offline, com uma thread, backend `neon-dotprod`, contexto alocado de 2048, CPU lógica 0 verificada em 24 de 24 amostras e limite de contêiner de 8 GiB. O cenário curto tem 84 tokens de prompt e gera até 32. O cache de páginas do SO ficou sem controle. A tabela usa cache de prefixo desligado e mostra p50 e p95 (4 observações por modelo).

| Modelo | TTFT s | Prefill tok/s | Decode tok/s | Latência total s | RSS máximo, MiB |
|---|---:|---:|---:|---:|---:|
| 0,5B Q8 | 1,49 / 1,66 | 78,68 / 83,46 | 32,31 / 32,97 | 2,61 / 2,78 | 545 |
| 0,5B Q5 | 1,60 / 1,71 | 63,18 / 64,28 | 27,75 / 27,98 | 2,89 / 3,01 | 339 |
| 1,5B Q8 | 5,24 / 5,29 | 21,51 / 22,44 | 10,93 / 11,12 | 8,64 / 8,72 | 1.677 |

O Q5 reduziu o RSS em cerca de 38% e o decode mediano em 14% frente ao Q8 do mesmo estudante. O professor ficou dentro da memória e entregou cerca de 34% do decode do estudante Q8. São comparações dos originais nesse cenário. As amostras brutas e o cache de prefixo aquecido estão em `build/distillation/bench-linux-rapido/`. Com n=4, o p95 descreve apenas a dispersão observada nesta triagem.

No cenário longo foram 2026 tokens de prompt e 16 de saída. A bateria de dois cenários verificou afinidade nas 16 amostras. O cache de prefixo aquecido e o frio tiveram duas observações por modelo e cenário. A tabela mostra p50 e p95 no cenário longo com cache de prefixo desligado. O p95 com n=2 é descritivo.

| Modelo | TTFT s | Prefill tok/s | Decode tok/s | Latência total s | RSS máximo, MiB |
|---|---:|---:|---:|---:|---:|
| 0,5B Q8 | 40,06 / 40,09 | 51,20 / 51,39 | 18,92 / 19,20 | 41,08 / 41,10 | 590 |
| 1,5B Q8 | 91,15 / 91,47 | 22,61 / 22,69 | 8,49 / 8,56 | 93,57 / 93,91 | 1.783 |

As amostras longas e as amostras com ambos os estados de cache de prefixo estão em `build/distillation/bench-linux-longo/`. O professor também ficou abaixo de 8 GiB no cenário longo.

## Reproduzir as referências

As saídas destes comandos ficam em caminhos ignorados pelo Git. As duas primeiras invocações verificam os pesos originais pelos pins do conversor.

```sh
bun scripts/convert.ts fetch-qwen2 downloads/qwen2.5-0.5b-instruct-src --size 0.5b
bun scripts/convert.ts fetch-qwen2 downloads/qwen2.5-1.5b-instruct-src --size 1.5b
make BUILD=build/distillation-cli build/distillation-cli/smolmoe build/distillation-cli/smolmoe-bundle build/distillation-cli/smolmoe-quantize
bun scripts/convert.ts qwen2 downloads/qwen2.5-1.5b-instruct-src build/distillation/qwen2.5-1.5b-instruct --threads 2
SMOLMOE_BUILD=build/distillation-cli SMOLMOE_QWEN15_SOURCE=downloads/qwen2.5-1.5b-instruct-src \
  bun test --timeout 600000 tests/convert-hf.test.ts tests/convert-cli.test.ts tests/convert-config.test.ts tests/convert-qwen.test.ts
```

O comando abaixo roda somente as 90 dúvidas históricas. Cada chamada retoma pelo JSONL se já houver resultados com os mesmos hashes. As opções históricas são as do avaliador, com contexto 4096 e número de threads implícito.

```sh
items=$(bun -e 'console.log(require("./tests/evals/manutencao/duvidas.json").itens.map(x=>x.id).join(","))')
SMOLMOE_BUILD=build/distillation-cli bun scripts/eval-manutencao.ts \
  --modelo models/qwen2.5-0.5b-instruct --itens "$items" --saida build/distillation/historico-0.5b.jsonl
SMOLMOE_BUILD=build/distillation-cli bun scripts/eval-manutencao.ts \
  --modelo build/distillation/qwen2.5-1.5b-instruct --itens "$items" --saida build/distillation/historico-1.5b.jsonl
cat build/distillation/historico-0.5b.jsonl build/distillation/historico-1.5b.jsonl > build/distillation/historico-pareado.jsonl
bun scripts/eval-manutencao.ts --resumo-so --saida build/distillation/historico-pareado.jsonl
```

Os arquivos `tokenizer_config.json` e `generation_config.json` são obtidos do mesmo repositório e revisão que cada checkpoint. Conferir os SHA-256 do [manifesto](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/DISTILLATION-MANIFEST.json). O conversor oficial usa configuração, tokenizer e pesos, enquanto a auditoria HF e o treino usam também os dois arquivos de metadados.

Para repetir o benchmark em Linux ARM64, compile a CLI a partir do mesmo checkout. A referência usou Bun 1.4.5, binário C com SHA-256 `3440343470b13291828b84e36df53b3cb79f55d3ffe6e375b2dfea18799d18ca` e a imagem ARM64 local `f5ebb705d755eab74aae1a83976d33fba8d116e3019f21d3b96c8bf6f5331c8c`. No contêiner, o checkout fica em `/work` e `build/distillation` é montado em `/artifacts`. A preparação usou GCC e Make. A execução usou `--network none --cpuset-cpus 0 --memory 8g` no Podman.

```sh
printf '%s\n' 'Responda em português do Brasil. Seja direto e preserve a informação verificável.' > /artifacts/sistema.txt
bun scripts/distillation/benchmark.ts --rapido --cpu 0 --tokens 32 \
  --binario /artifacts/linux-cli/smolmoe --sistema /artifacts/sistema.txt --saida /artifacts/bench-linux-rapido \
  --modelo d0q8=models/qwen2.5-0.5b-instruct --modelo d0q5=/artifacts/qwen2.5-0.5b-q5 \
  --modelo professor=/artifacts/qwen2.5-1.5b-instruct
bun scripts/distillation/benchmark.ts --rodadas 2 --cpu 0 --tokens 16 \
  --binario /artifacts/linux-cli/smolmoe --sistema /artifacts/sistema.txt --saida /artifacts/bench-linux-longo \
  --modelo d0q8=models/qwen2.5-0.5b-instruct --modelo professor=/artifacts/qwen2.5-1.5b-instruct
```

Para a auditoria de referência, a partir da raiz do checkout:

```sh
uv venv --python 3.12 build/distillation-venv
uv pip install --python build/distillation-venv/bin/python -r research/distillation/requirements-macos-arm64-py312.lock
build/distillation-venv/bin/python research/distillation/parity.py \
  --source downloads/qwen2.5-0.5b-instruct-src --model models/qwen2.5-0.5b-instruct/model.smoe \
  --binary build/distillation-cli/smolmoe --output build/distillation/parity-0.5b-integer.json
```

Para testar o treino, a exportação e a avaliação sem um conjunto real:

```sh
OMP_NUM_THREADS=1 build/distillation-venv/bin/python -m unittest discover -t research/distillation -s research/distillation/tests -v
SMOLMOE_BUILD=build/distillation-cli bun test tests/distillation.test.ts
```

## Limites da evidência

Para medir ganho real, ainda são necessários dados de treino e desenvolvimento com licença e respostas verificadas e um teste independente sob custódia. O histórico é material reservado. A lista de exclusão contém 399 hashes de perguntas normalizadas e cobre igualdade textual. Paráfrases e independência por cenário exigem revisão dos conjuntos externos. A afinidade foi comprovada dentro do Linux da VM. O treino integral depende de medir custo de passo e memória do piloto sob orçamento definido.

Com efeito verdadeiro de +10 pontos percentuais e 30% de discordância, o cálculo binomial do teste do sinal dá aproximadamente 79% de poder em 240 itens e 33% em 90 itens. São estimativas para a significância estatística, baseadas nessas hipóteses, antes dos demais critérios de recomendação.

O estudante em FP32 com gradientes e dois momentos AdamW, mais o professor em BF16, requer cerca de 11 GB nominais antes das ativações, memória temporária do otimizador e buffers. A estimativa deriva dos checkpoints de aproximadamente 0,99 GB e 3,09 GB em BF16. O treino integral não foi iniciado. O teto de inferência e o orçamento de treino são independentes.

Retomar pela investigação numérica no Q8 oficial, reexecutando `parity.py` com uma saída nova depois de corrigir o residual. Após a aprovação da paridade, com os conjuntos revisados e o teste independente reservado, preencher `research/distillation/data/manifest.json` e iniciar o piloto com `PYTHONPATH=research/distillation build/distillation-venv/bin/python -m smdistill train --config research/distillation/configs/d1-sft.json`.

## Confronto exploratório com as perguntas geradas

Avaliamos os dois Qwen Q8 originais em 30 das 1.020 perguntas geradas pelo Claude Code, dez por sistema. A amostra e a rubrica foram fixadas antes da correção cega por IA. Ambos usaram a CLI C99 offline, com 2048 posições, uma CPU lógica por contêiner e o mesmo prompt. Com teto de 160 tokens, o 0,5B fez **0/30** acertos e o 1,5B, **1/30**. Incluindo respostas parciais, obtiveram **8/30** e **19/30**, respectivamente. Houve orientações arriscadas em 2 respostas do 0,5B e 4 do 1,5B, incluindo a falta de recuperação de acesso em um cenário de mudança de IP por SSH.

O teto foi atingido em 25 respostas do 0,5B e 9 do 1,5B. Uma checagem de seis pares a 256 tokens preservou os 12 prefixos e não mudou nenhuma nota. O resultado anterior de 9/90 e 35/90 permanece reproduzido na avaliação histórica. O confronto sintético, com outra rubrica e outro prompt, sugere vantagem em respostas parcialmente úteis. A diferença em acertos completos ficou inconclusiva. A correção carece de revisão humana independente e o teste não inclui um estudante destilado.

O relatório completo, a amostra congelada, os hashes, as notas e os resultados estão em `build/distillation/confronto-claude/relatorio.md` (arquivo local), junto dos registros ignorados pelo Git.

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/resultados/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/DISTILLATION-RESULTS.md)
