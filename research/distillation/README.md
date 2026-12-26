# Destilação (pesquisa isolada)

Treino dos braços D1 a D5 do [plano](../../docs/PLANO-DESTILACAO.md). Nada aqui entra no runtime C99 nem no build
de produção. Este código ainda não produziu nenhum resultado de qualidade.

| Braço | `arm` | Respostas | Perda |
| --- | --- | --- | --- |
| D1 | `sft` | dados | entropia cruzada |
| D2 | `fkl` | dados | KL(professor ‖ estudante) |
| D3 | `minillm` | mistura professor–estudante por token | KL reversa, passo único + longo prazo |
| D4 | `gkd` | estudante atual com probabilidade `gkd_lambda` por passo, senão dados | a mesma do D2 |
| D5 | comando `prune` | – | poda do MLP com recuperação via D2 |

## Preparar

Os comandos rodam nesta pasta. A instalação usa a rede. As demais etapas rodam offline.

```sh
cd research/distillation
python3.12 -m venv .venv
.venv/bin/pip install -r requirements.txt
.venv/bin/python -m unittest discover -s tests -t .
```

Os testes criam modelos minúsculos e dados sintéticos em um diretório temporário. Não baixam nada.

## Modelos e dados

Coloque os checkpoints Hugging Face em `data/models/` (ignorado pelo Git), com `config.json`, `tokenizer.json` e
`*.safetensors`. Inclua `tokenizer_config.json`, `generation_config.json` e `LICENSE` quando existirem. Confira o par:

```sh
.venv/bin/python -m smdistill audit \
  --student data/models/qwen2.5-0.5b-instruct --teacher data/models/qwen2.5-1.5b-instruct
```

Cada linha do JSONL tem exatamente `id` e `messages`, na ordem system, user, assistant. Pode haver mais pares
user/assistant. Só a última resposta entra na perda.

```json
{"id": "caso-1", "messages": [{"role": "system", "content": "..."}, {"role": "user", "content": "..."}, {"role": "assistant", "content": "..."}]}
```

O treino só lê arquivos descritos em um manifesto com hash, origem e licença. O `split` é `train` ou `calibration`
(usado pela poda). Para excluir as perguntas históricas, gere antes a lista de hashes a partir de um JSONL com linhas
`{"prompt": "..."}`:

```sh
.venv/bin/python -m smdistill hash-prompts --input /caminho/historicos.jsonl --output data/exclusoes.txt
.venv/bin/python -m smdistill manifest --data data/treino.jsonl --split train \
  --source "origem" --license "licença" --exclusions data/exclusoes.txt --output data/manifest.json
```

O manifesto nasce com `no_historical_evals` e `not_generated_by_this_project` em `false`. Revise os dados e mude ambos
para `true` após confirmá-los. A exclusão compara o texto normalizado, então agrupe as paráfrases antes de dividir os
conjuntos. Para usar treino e calibração juntos, acrescente a segunda entrada em `files`.

## Treinar, retomar e exportar

Os arquivos em `configs/` são o piloto do [protocolo](../../docs/DISTILLATION.md): 8 passos, 1 exemplo por passo, até
192 tokens de prompt e 64 de resposta. `max_loss_tokens` é 512, ou seja, 8 × 64. Um exemplo maior gera erro. Todos os
campos estão escritos, inclusive os que o braço ignora, e só `arm`, `teacher` e `output_dir` mudam entre os quatro.
Mantenha isso nas próximas configurações: os padrões do código são maiores que os do piloto. Os valores não foram
ajustados. Caminhos relativos partem da pasta do arquivo de configuração.

```sh
.venv/bin/python -m smdistill train --config configs/d2-fkl.json --stop-after 4
.venv/bin/python -m smdistill train --config configs/d2-fkl.json --resume
.venv/bin/python -m smdistill export --run ../../build/distillation/d2-seed42 \
  --output ../../build/distillation/d2-seed42-hf
```

Poda, com recuperação pelo D2 (na configuração, `student` é o modelo podado e `teacher` o intacto):

```sh
.venv/bin/python -m smdistill prune --student ../../build/distillation/d2-seed42-hf \
  --manifest data/manifest.json --width 4256 --output ../../build/distillation/d5-4256-hf
```

Dentro do repositório, saídas só podem ir para `build/distillation/` ou `outputs/`. Nenhum comando sobrescreve uma
exportação ou uma execução existente.

- `run.json`: configuração, hashes, auditoria, versões e adaptações.
- `metrics.jsonl`: perda, norma do gradiente, tokens de prompt, perda, geração e professor, tempo e pico de RSS.
- `checkpoints/`: pesos, otimizador, RNG e cursor dos dados. `keep_last` controla quantos ficam.
- `status.json`: motivo da parada e totais.

Exportações e checkpoints são montados em uma pasta `.tmp-*` exclusiva, ao lado do destino, e só ela é removida no fim
ou em caso de erro. Se o processo for morto, a pasta fica e pode ser apagada à mão.

Tempos em `metrics.jsonl`, em segundos de relógio por atualização:

| Campo | O que mede |
| --- | --- |
| `seconds` | atualização inteira, incluindo geração na primeira atualização de cada amostra |
| `rollout_seconds` | a geração das respostas, com estudante e professor |
| `teacher_sampling_seconds` | tempo do professor dentro da geração em D3, incluído em `rollout_seconds` |
| `teacher_loss_seconds` | o professor na perda, com `log_softmax` |
| `seconds_total` | os mesmos quatro, acumulados e preservados na retomada |

Em CUDA e MPS a execução é assíncrona, então a fila do dispositivo é sincronizada no início e no fim de cada intervalo.
Isso evita atribuir ao professor trabalho pendente do estudante, mas pode deixar o treino um pouco mais lento, sobretudo
no D3, com duas sincronizações por token gerado. Em CPU não há sincronização. Uma geração descartada por
`max_loss_tokens` entra em `seconds_total` do `status.json`, mas não nos contadores de tokens.

## Decisões que afetam a comparação

- **Vocabulário auditado:** a auditoria exige equivalência semântica entre os dois `tokenizer.json`, em todos os IDs. No
  Qwen2.5 são 151.665: 151.643 da base e 22 em `added_tokens`.
- **Suporte de saída:** nos quatro braços, a perda e a geração renormalizam sobre a base mais o EOS `<|im_end|>`, 151.644
  IDs no Qwen2.5. Ficam de fora os demais `added_tokens`, inclusive padding, início de turno e marcadores de ferramenta,
  e as linhas da cabeça sem token. É o bloqueio padrão do runtime C99 ao gerar. O chat com ferramentas ligadas libera os
  marcadores de chamada em algumas mensagens, caso que o treino não cobre. A restrição vale só para os logits de
  resposta: prompts, padding e lotes mantêm os IDs originais.
- **Massa fora do suporte:** `off_support_mass` é a probabilidade média que o estudante dá a tudo o que foi excluído,
  incluindo os `added_tokens`.
- **Relatório da auditoria:** `vocabulary` descreve os IDs auditados e `output` a saída válida, com `excluded_ids`.
  `eos_id` e `pad_id` são os IDs que o treino usa. O `generation_eos` de cada modelo é só informativo: o
  `<|endoftext|>`, que o Qwen também lista como EOS, não encerra respostas aqui.
- **Template:** o ChatML segue a segmentação de `src/tokenizer_qwen.c`. Textos com tokens de controle são recusados.
- **Máscara:** construída por comprimento. O EOS conta na perda mesmo se tiver o mesmo ID do padding. Máscara
  malformada, resposta vazia ou contagem de tokens divergente geram erro antes da atualização.
- **Prefixo:** professor e estudante avaliam cada token da resposta condicionado ao prefixo dele na mesma sequência,
  seja ela dos dados ou gerada.
- **Limites:** exemplos longos geram erro ou são pulados (`oversize`), nunca cortados. `max_steps` conta atualizações do
  otimizador. `max_loss_tokens` para antes do passo que o ultrapassaria.
- **Amostragem:** temperatura explícita, sem top-p, top-k ou penalidade de repetição. Uma amostra que atinge o limite
  fica sem EOS.
- **Precisão:** o estudante treina em FP32. A exportação arredonda para BF16 e confere os tensores gravados.
- **Retomada:** exige configuração, dados, código de `smdistill/` e versões iguais, incluindo a do sistema operacional.
  Dos modelos, compara os hashes de pesos, `config.json` e `tokenizer.json`, e os de `generation_config.json`,
  `tokenizer_config.json` e do índice dos pesos quando existirem. Os testes cobram igualdade exata em
  CPU com uma thread. MPS e CUDA ficam fora dessa verificação.

## D3: o que foi implementado

O Codex conferiu a implementação com as [seções 2.2 e 2.3](https://arxiv.org/html/2306.08543) do artigo: a Eq. 7 e os
pesos de importância por token foram confirmados, e o clipping foi corrigido para a razão do Algoritmo 1. Com professor
p, estudante q e mistura m = αp + (1 − α)q, o gradiente estimado, antes do clipping, é:

```text
soma em t de  w_t · [ ∇ KL(q ‖ p) no prefixo t  −  R_{t+1} · ∇ log q(y_t) ]
w_t     = q(y_t) / m(y_t)
R_{t+1} = média, nos tokens posteriores a t, de log p(y) − log q(y)
```

O primeiro termo usa o vocabulário inteiro do suporte. O segundo é o gradiente de `−min(ρ_t · R, clip(ρ_t) · R)`, com
`ρ_t = q(y_t) / m(y_t)`, q atual, m fixa na geração e limites 1 ± `ppo_clip`. A razão já contém o peso de importância.
Quando α > 0, ela difere de 1 já na primeira atualização, e o clipping pode zerar o termo de longo prazo de um token
mesmo com `updates_per_sample` igual a 1.

Os testes enumeram todas as sequências de uma distribuição pequena. Com α = 0 e sem normalizar o retorno, eles comparam
a esperança do estimador com o gradiente exato da KL reversa. Com α > 0, fazem o mesmo usando os pesos acumulados e sem
clipping, que introduz viés de propósito.

Adaptações e escolhas desta implementação:

- A perda auxiliar de linguagem em corpus de pré-treino foi omitida.
- O aquecimento supervisionado é externo: use em `student` uma exportação do D1.
- `w_t` por token aproxima o produto acumulado, como no artigo, e introduz viés quando α > 0.
- O retorno é dividido pelo número de tokens futuros, no mínimo 1.
- A soma é dividida pelos tokens de resposta do passo, não pelo número de sequências.
- Não há escala nem corte de recompensa.
- Com `updates_per_sample` maior que 1, o retorno e o peso do passo único ficam fixos nos valores da geração. Só a razão
  do termo de longo prazo acompanha o estudante.
- Uma amostra cortada pelo limite encerra o retorno ali.

No D5, a importância de um canal é a média do valor absoluto da entrada de `down_proj` em cada exemplo, agregada por
L2 entre exemplos. O valor absoluto é uma escolha desta implementação.
