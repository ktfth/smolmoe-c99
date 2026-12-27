# Teste de carga

Examine tempos, consumo de recursos e regressões no teste de carga dos catálogos.

> **Desenvolvimento e pesquisa** · Esta página acompanha a branch main e pode incluir recursos posteriores à v0.6.0. [Como compilar](https://smolmoe-c99.aldeia-viva.com.br/compilacao/)

26 de dezembro de 2026 · Apple M1 Pro, 16 GiB · macOS arm64

## Como a medição foi feita

A base é `56de209`, extraída com `git archive` e compilada no mesmo Mac com o mesmo compilador, as mesmas opções e `-O3`. A candidata é o conteúdo local de `audit/manuais-granite`. O Claude Code escreveu a bateria estratificada. O Codex montou uma amostra independente, revisou os oráculos, executou as duas baterias e analisou os resultados. Ambiente e hashes (`build/audit/stress/ambiente.txt`)

A consulta é medida de ponta a ponta, em um processo novo por pergunta e com arquivos já aquecidos no cache do sistema. O tempo inclui iniciar o binário, ler e interpretar o catálogo, recuperar a página e imprimir o trecho. As consultas nessa etapa rodam uma por vez. O braço equivalente na base usa `--chat --tokenize-only` com o mesmo catálogo, configuração e tokenizer, sem abrir pesos. Como a base ainda não tinha `--buscar-manual`, a comparação de regressão do caminho antigo usa `--chat --tokenize-only` dos dois lados.

Conto separadamente falha operacional, página ou conteúdo divergente e ausência esperada. Para uma consulta válida que deveria encontrar trecho, código 2 entra como perda de cobertura. Para perguntas propositalmente sem página, código 2 com saída vazia é o resultado correto. O limite operacional é zero crashes, sinais inesperados, timeouts e falhas de uso para as entradas válidas. A meta de latência do relatório anterior é p95 de até 250 ms. Na comparação do caminho existente, uso 5% como tolerância prática, com piso de 2 ms na mediana e 5 ms no p95 para acomodar ruído de processos curtos.

## Consultas à CLI

| Bateria | Casos | p50 | p95 | p99 | Máximo |
|---|---:|---:|---:|---:|---:|
| Codex, nomes distintos em 13 estratos de catálogo | 1.200 | 44,39 ms | 45,93 ms | 46,64 ms | 47,78 ms |
| Claude Code, páginas, tarefas curadas e casos sem correspondência | 1.235 | 44,92 ms | 46,08 ms | 47,33 ms | 50,54 ms |
| Replay ASan/UBSan do corpus do Claude Code | 1.235 | 68,56 ms | 69,96 ms | 70,79 ms | 72,24 ms |

Na amostra de 1.200 nomes, cada consulta terminou com código 0, página e fonte esperadas e bloco válido. A vazão serial foi de **22,4 consultas por segundo**. Manifesto (`build/audit/stress/nomes-manifesto.jsonl`) · Resultados (`build/audit/stress/nomes-resultados.jsonl`)

Os dois manifestos somam **2.435 perguntas distintas**, contando uma só vez cada pergunta normalizada. No corpus do Claude Code, as 1.100 consultas por nome passaram. Entre as 85 curadas, 77 passaram (**90,6%**). Das 50 perguntas sem página esperada, 45 foram recusadas corretamente (**90,0%**). As 13 divergências foram de conteúdo. A rodada teve **zero falhas operacionais e zero gravações** nas áreas monitoradas. Catálogo e binário mantiveram seus hashes. A vazão dessa rodada ficou em 22,2 consultas/s pelo tempo de processo. Manifesto (`build/audit/stress/manifesto.jsonl`) · Resumo (`build/audit/stress/resumo-busca.json`) · Divergências (`build/audit/stress/falhas-busca.jsonl`)

A consulta por nome sustenta o resultado de estabilidade e velocidade. A busca por tarefa ficou abaixo de 95% no corpus curado. Houve falsos positivos em perguntas comuns, como a pergunta sobre saudade que recuperou `git rebase`. Mais grave, uma pergunta de leitura sobre memória livre recuperou a página de limpeza de cache `docker-buildx-prune`. O teste se limitou a consultar e nenhum exemplo foi executado. Esse resultado pesa contra oferecer exemplos por intenção sem um filtro de relevância e de operações de escrita.

No replay instrumentado, os 1.235 códigos e hashes de stdout e stderr coincidiram com o binário otimizado. Houve **zero diagnósticos ASan/UBSan, zero crashes, zero timeouts e zero gravações** nas áreas monitoradas. O detector de vazamentos ficou desativado. Os tempos instrumentados medem a execução sob sanitizers. Resumo ASan/UBSan (`build/audit/stress/resumo-asan.json`)

## Caminho existente do chat

Os **160 pares** com o mesmo catálogo e tokenizer devolveram os mesmos códigos e os mesmos bytes em stdout e stderr. A mediana foi **54,23 → 54,17 ms**. O p95 passou de **55,46 → 55,64 ms**, diferença de **+0,32%**. O p99 foi de **56,11 → 56,33 ms**. A mediana das diferenças pareadas foi de **−0,02 ms**, com intervalo bootstrap descritivo de 95% entre **−0,10 e +0,06 ms**. A variação observada fica dentro do critério definido. Pares brutos (`build/audit/stress/nomes-pares.jsonl`)

## Geração e criação de catálogo

O gerador do catálogo ampliado levou **806,3 ms na base e 809,6 ms na candidata**, uma diferença de **+0,4%** na mediana de cinco pares alternados, com as fontes locais e sem download. Tempos brutos (`build/audit/stress/gerador.json`)

Com pesos reais e o mesmo catálogo, os **20 pares de chat** mantiveram a resposta e as mensagens de recuperação idênticas. O teste exploratório com `--fast` mostrou **+9,8% na mediana das razões pareadas do tempo total** do Granite e **+1,3%** no Qwen 0,5B. Mantive o primeiro achado e ampliei o controle. Rodada exploratória (`build/audit/stress/geracao.json`)

No controle com o kernel padrão, quatro threads e ordem ABBA/BAAB, o Granite teve **−3,7% de tempo total**, **−2,1% de tempo de CPU** e **+2,4% de tokens/s** na mediana dos seis blocos base/candidata. Os três blocos que compararam a base consigo mesma tiveram **+5,7% no tempo total** e **−1,9% em tokens/s**. O controle com o kernel padrão não reproduziu a perda inicial. A variação na mesma máquina impede tratar essas diferenças pequenas como ganho consolidado. Controle e medições individuais (`build/audit/stress/controle-geracao.json`)

Repeti também o controle com `--fast`, após aquecimento dos dois executáveis. O tempo total mediano por bloco variou **+0,05%**, o tempo de CPU **−0,35%** e os tokens/s **−2,16%**. Os três blocos base/base deram **−0,09%** no tempo total e **+1,64%** em tokens/s. O aumento de +9,8% da rodada exploratória ficou sem reprodução nesse desenho. A alteração ficou dentro da tolerância de 5% nos controles de geração. Controle com kernels rápidos (`build/audit/stress/controle-fast.json`)

## Limites observados

Nos testes adicionais, a consulta direta e o executável Granite empacotado ficaram em **10,6 MiB de pico de RSS** na mediana de oito processos por binário. O caminho empacotado respondeu sem abrir o checkpoint. Esta é uma medida de memória para consulta, separada da memória usada ao gerar texto. RSS (`build/audit/stress/rss.json`)

O recuperador existente lê até os últimos 1.023 bytes para buscar por nome. As consultas longas que deixaram `tar` fora desse trecho perderam a correspondência com saída normal de ausência. O número de palavras candidatas também é limitado. Com centenas de palavras curtas no preenchimento, até o comando no fim ficou fora da seleção na sonda. O comportamento foi reproduzido no executável avulso, no empacotado e com ASan/UBSan. Casos de janela (`build/audit/stress/janela.json`)

A sonda anterior de velocidade usava `--fast`. Corrigi no relatório anterior a descrição desse parâmetro. Ele seleciona os kernels rápidos e mantém a verificação dos pesos. [Relatório anterior](https://smolmoe-c99.aldeia-viva.com.br/granite/)

## Reprodução

Os scripts e resultados brutos estão em `build/audit/stress/`, fora dos arquivos versionados. O teste de nomes usa o manifesto de cada execução e o harness do Claude Code preserva o manifesto original quando se roda `preparar` novamente com o mesmo catálogo.

```sh
base=$(mktemp -d)
git archive 56de209 | tar -x -C "$base"
make -C "$base" -j4 all
make -j4 BUILD=build/audit/perf-current all
python3 build/audit/stress/verificador-codex.py "$base"
python3 build/audit/stress/bateria.py preparar
python3 build/audit/stress/bateria.py buscar --binario build/audit/perf-current/smolmoe --asan build/asan/smolmoe
```

O binário em `build/asan/smolmoe` é o build instrumentado. Use uma pasta de resultados nova para preservar a rodada anterior. O código de saída 4 do harness registra divergência de conteúdo. Os status dos processos testados aparecem à parte no JSONL.

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/carga/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/RELATORIO-CARGA-MANUAIS.md)
