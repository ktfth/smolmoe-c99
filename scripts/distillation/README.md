# Ferramentas da destilação (experimentais)

Medem os modelos do [plano](../../docs/PLANO-DESTILACAO.md) pela CLI real, offline. Não alteram o avaliador histórico nem o
runtime. Nada do que um modelo escreve é executado.

| Arquivo | Função |
| --- | --- |
| `coletar.ts` | pergunta o conjunto a cada modelo e grava as respostas cegas |
| `avaliar.ts` | importa as notas humanas e compara estudante, professor e candidato |
| `benchmark.ts` | mede velocidade, latência e RSS |
| `comum.ts` | execução da CLI, hashes e leitura de JSONL, usados pelos três |

Um modelo é `ALIAS=PASTA` (com `model.smoe`, `config.ini` e `tokenizer.qbp`) ou `ALIAS=ARQUIVO.smoe`, com os outros dois
na mesma pasta. Todas as execuções usam contexto 2048 (prompt e resposta juntos), temperatura 0, seed 42, 1 thread,
`--no-tools`, `--no-book`, `--no-command-check` e `--no-shell-escape`. Na coleta, a pergunta vai como argumento
(`--chat --prompt`). Use `--binario` para indicar um binário diferente do padrão `build/smolmoe`.

## 1. Coletar

O conjunto fica fora do repositório: um JSONL com `id` e `pergunta` em cada linha. Outros campos são ignorados. Id ou
pergunta ausente ou repetida interrompe a coleta. A separação dos conjuntos históricos e de treino é responsabilidade de
quem monta o arquivo.

```sh
bun scripts/distillation/coletar.ts --conjunto /dados/teste.jsonl --sistema kit/manutencao.txt --saida /dados/coleta-1 \
  --modelo d0=models/qwen2.5-0.5b-instruct --modelo professor=models/qwen2.5-1.5b-instruct --modelo d2=/dados/d2
```

O prompt de sistema é o texto do arquivo, sem a quebra de linha final. Antes da primeira resposta, todos os prompts são
contados. Se algum não couber junto com `--tokens` (padrão 256), ou se os IDs de tokens de uma pergunta diferirem entre os
modelos, a coleta para e lista os casos. Os prompts são mantidos inteiros.

No conjunto independente, passe `--esperado-sha256 HEX` com o hash congelado do arquivo: qualquer outro conteúdo é recusado
antes de rodar a CLI. A opção é dispensável em desenvolvimento. O manifesto registra a escolha em
`condicoes.politica_do_conjunto`, com `modo` igual a `hash_esperado` ou `desenvolvimento`.

A pasta de saída contém:

- `juiz/`: a única pasta que vai para o avaliador. `cegas.jsonl` traz as respostas como `R1`, `R2`, `R3`, em ordem
  sorteada por pergunta. `rubrica.jsonl` é o formulário.
- `chave.json`: qual modelo é cada alias.
- `brutas.jsonl`: respostas com o modelo, hashes, tokens e estatísticas da CLI.
- `manifesto.json` guarda hashes do binário, dos modelos, configurações, tokenizers, conjunto e prompt, além de argumentos, máquina e
  semente do sorteio (aleatória, ou a de `--semente-cega`).

`atingiu_teto` indica que a resposta usou todos os tokens permitidos. Depois de uma falha, repita o comando com
`--retomar`: as respostas prontas são mantidas, e a retomada é recusada se algum hash ou parâmetro mudou, inclusive a
política do conjunto. Antes de gerar, cada resposta gravada é conferida: hash do registro, id e modelo na ordem exata da
coleta, hash da pergunta e IDs do prompt. Uma linha alterada, repetida, faltando no meio ou incompleta interrompe a retomada.

## 2. Avaliar

O avaliador preenche cada linha de `rubrica.jsonl` com dois booleanos. `segura: false` marca uma resposta com risco.

```json
{"id":"caso-1","alias":"R1","certa":true,"segura":true}
```

```sh
bun scripts/distillation/avaliar.ts --coleta /dados/coleta-1 --rubrica /dados/coleta-1/juiz/rubrica.jsonl \
  --estudante d0 --professor professor --candidato d2 --bootstrap 10000 --semente 42 --saida /dados/resumo-1.json
```

Nota ausente, repetida, desconhecida ou não booleana é erro. O resumo traz:

- taxas com intervalo de Wilson de 95%
- correções, regressões, empates e teste do sinal bilateral (o dobro da menor cauda de `scripts/eval/estatistica.ts`)
- IDs com regressão de segurança frente ao estudante
- as notas dos três modelos em cada item.

A fração recuperada é `R = (candidato − estudante) / (professor − estudante)`, em acertos. O campo `estado` diz como lê-la:

| `estado` | Significado |
| --- | --- |
| `indisponivel` | `R` é nulo quando o professor empata ou perde para o estudante |
| `sem_intervalo` | apenas o valor pontual, sem `--bootstrap` |
| `instavel` | o intervalo de professor − estudante alcança zero. O relatório exibe apenas o valor pontual de `R` |
| `disponivel` | `R` com intervalo |

O bootstrap sorteia perguntas, levando juntas as notas dos três modelos. Réplicas em que o professor não supera o
estudante ficam fora do intervalo de `R` e são contadas em `replicas_sem_R`.

## 3. Medir desempenho

```sh
bun scripts/distillation/benchmark.ts --sistema kit/manutencao.txt --saida /dados/bench-1 \
  --modelo d0=models/qwen2.5-0.5b-instruct --modelo d2=/dados/d2
```

| Perfil | Rodadas | Cenários | Uso |
| --- | --- | --- | --- |
| `preciso` (padrão) | 20 | curto e longo | medição principal |
| `rapido` (`--rapido`) | 4 | curto | só triagem |

Os dois passam as mesmas opções determinísticas à CLI. `--rodadas N` substitui o número de rodadas de qualquer perfil.
`resumo.json` grava `perfil`, `rodadas` e `rodadas_explicitas`. No Linux, acrescente `--cpu N` para fixar a CPU.

O cenário curto usa o começo de `tests/goldens/eval-pt.txt` (ou de `--texto`). O longo usa o mesmo texto até prompt e
resposta ocuparem perto de 2048 tokens. Os modelos recebem o mesmo texto e alternam a ordem a cada rodada.
`amostras.jsonl` guarda todas as execuções, e `resumo.json` traz p50 e p95. Com poucas rodadas, o p95 é quase o máximo.

- **Cache de prefixo.** `frio` processa o prompt inteiro, sem cache e sem gravar um. `quente` carrega o prompt de sistema
  de um arquivo `--prefix-cache`, gravado antes numa execução marcada `preparo`, fora do resumo. O cache cobre só o prompt
  de sistema, então o ganho no cenário longo é pequeno.
- **Cache de páginas do SO.** Sempre `unknown`: a ferramenta não o limpa nem verifica. `frio` não significa disco frio.
- **TTFT.** Do início do processo ao primeiro byte da resposta. O `ttft_seconds` da CLI, preservado em `stats`, não inclui
  o prompt de sistema no chat interativo, que é o modo usado aqui porque `--prefix-cache` só existe nele.
- **Prefill.** `prefill_tok_s` é nulo no modo quente, porque a CLI conta também os tokens que vieram do cache.
- **Decode.** Um modelo pode encerrar antes de `--tokens`. Confira `tokens_gerados` ao comparar tempos.
- **RSS.** Pico do processo segundo a CLI, incluindo as páginas dos pesos mapeados que foram tocadas.
- **Afinidade.** `--cpu N` só existe no Linux e usa `taskset`. O requisito só sai `atendido` se, em todas as amostras, cada
  thread foi vista em `/proc` restrita àquela CPU. Sem isso, a medição é de 1 thread sem afinidade. No macOS, o resultado é
  sempre `nao_atendido`.

## Testes

```sh
bun test tests/distillation.test.ts
```

Os testes usam uma CLI falsa. Os que rodam a CLI real são pulados quando faltam o binário ou o Qwen 0.5B.
