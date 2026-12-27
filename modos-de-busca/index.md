# Modos de busca

Compare a precisão e a latência dos modos rápido e preciso na busca por exemplos.

> **Desenvolvimento e pesquisa** · Esta página acompanha a branch main e pode incluir recursos posteriores à v0.6.0. [Como compilar](https://smolmoe-c99.aldeia-viva.com.br/compilacao/)

26 de dezembro de 2026 · Apple M1 Pro · macOS arm64

## Resultado

O modo **preciso** é o padrão quando um catálogo está ativo. Ele prioriza página, plataforma e exemplos pertinentes, usa a intenção em famílias de tarefas com sinais suficientes e pode devolver ausência de trecho. Uma pergunta de leitura com operação excluída é buscada sem essa cláusula. O modo **rápido** procura o primeiro nome reconhecido conforme a plataforma e mostra o primeiro exemplo. Ele dispensa o índice de radicais, mantém as validações dos registros e dos textos exibidos e devolve código 2 quando a busca nominal não encontra página.

Os dois modos usam o mesmo arquivo `.smman`. A escolha vale para a consulta direta, para o chat do terminal e para a inicialização da janela desktop. O `--fast` seleciona kernels de geração. `--modo-manuais` seleciona a estratégia de recuperação.

```sh
build/smolmoe --buscar-manual --manuais manuais/todos.smman --prompt 'No Linux, como vejo a memória RAM disponível?'
build/smolmoe --buscar-manual --manuais manuais/todos.smman --modo-manuais rapido --prompt 'git status'
build/smolmoe-gui --manuais manuais/todos.smman --modo-manuais rapido
```

O Claude Code escreveu os modos, o roteamento, as proteções de contexto e as regressões. O Codex preparou os oráculos, compilou, revisou o código e executou as medições. A base comparativa é o binário da auditoria anterior, anterior aos dois modos. O remoto `main` continuou em `56de209` ao início desta rodada.

## Relevância

| Conjunto | Versão anterior | Preciso |
|---|---:|---:|
| Tarefas no conjunto exploratório de 80 perguntas | 6/28 | 27/28 |
| Recusas no conjunto exploratório | 23/30 | 30/30 |
| Tarefas no conjunto separado de validação | 2/20 | 19/20 |
| Recusas no conjunto separado de validação | 8/10 | 10/10 |

No conjunto exploratório, as 22 consultas nominais passaram nos dois modos. A proteção contra sugestões de limpeza foi testada com pedidos de memória livre, inclusive quando a frase nomeia explicitamente uma operação que quer excluir. O conjunto exploratório serviu ao ajuste do vocabulário. O conjunto separado mede a generalização em novas formulações. Base exploratória (`build/audit/modos/base-resumo.json`) · Exploratório final (`build/audit/modos/holdout-final-resumo.json`) · Base da validação (`build/audit/modos/base-validacao-resumo.json`) · Validação final (`build/audit/modos/holdout-validacao-final-resumo.json`)

O replay das **85 perguntas curadas** da auditoria anterior passou de **77/85 para 82/85**. As três divergências restantes foram a variante macOS de `du` ou `wc`, onde o oráculo exigia a página comum. As **50 perguntas sem página esperada** passaram de 45 para 50 recusas corretas. Em uma sonda adicional de 15 frases ambíguas, 13 foram recusadas. As duas outras recuperaram `ls` para “arquivos da minha memória de infância” e `ar` para uma pergunta sobre balões. Replay (`build/audit/modos/retro-final/resumo-busca.json`) · Ambiguidades (`build/audit/modos/ambiguidades-final.json`)

As tarefas sem nome tiveram 46 recusas em 48 no modo rápido. Nas duas restantes, ele reconheceu `zip` como nome do comando em pedidos que tratavam do formato do arquivo. O preciso acertou 46/48 tarefas no total. As duas divergências foram uma pergunta de extração de ZIP sem resposta e uma consulta de leitura de arquivo no PowerShell que selecionou a página errada.

## Desempenho

Em **1.200 consultas por nome**, os dois modos encontraram a página e a fonte esperadas em **1.200/1.200**, sem erro de execução, crash ou timeout.

| Modo | p50 | p95 | p99 | Máximo |
|---|---:|---:|---:|---:|
| Preciso | 44,08 ms | 44,84 ms | 45,52 ms | 48,51 ms |
| Rápido | 11,90 ms | 12,23 ms | 12,52 ms | 13,57 ms |

O p95 do rápido caiu **72,7%** em relação ao preciso. Na auditoria anterior, a mesma bateria nominal tinha p95 de 45,93 ms. O p95 do novo padrão ficou dentro dessa referência. Medições do binário final (`build/audit/modos/carga-final-resumo.json`)

Os tempos da CLI medem um processo por consulta, com o catálogo aquecido no cache de arquivos do sistema, sem carregar modelo. Os modos foram alternados em cada uma das 1.200 consultas. A sonda em processo mediu a média de 32 consultas consecutivas por pergunta depois de carregar a estrutura do catálogo uma vez. Os tempos de recuperação não incluem geração de texto.

| Com o catálogo carregado | p95 preciso | p95 rápido |
|---|---:|---:|
| 300 consultas por nome | 17,91 µs | 3,22 µs |
| 28 consultas por tarefa | 200,91 µs | 13,59 µs |

A sonda anterior à integração da busca por intenção teve p95 nominal de 5,34 µs no modo completo. O novo preciso acrescentou cerca de 12,6 µs nesse caminho em memória. Nos pedidos por tarefa, o modo rápido mede principalmente o custo de reconhecer que não há nome, enquanto o preciso pode selecionar e ordenar exemplos. Catálogo carregado (`build/audit/modos/carregada-resumo-final.json`)

## Verificação

- Suíte unitária C, **129 testes Bun aprovados**, **24 testes de interface aprovados**, compilação da GUI macOS e smoke do chat interativo. C (`build/audit/modos/testes-c-final.log`) · Bun (`build/audit/modos/testes-bun-final.log`) · Interfaces (`build/audit/modos/interfaces.json`)
- **260 entradas em cada modo**, sob ASan/UBSan, sem falhas operacionais. Mais 32 sondas com negações, pontuação e perguntas longas exercitaram os limites do modo preciso. ASan/UBSan (`build/audit/modos/instrumentado-final-resumo.json`) · Limites (`build/audit/modos/sondas-limite.json`)
- CLI nativa, desktop, módulos WASI/web e binário empacotado do Granite compilados. O executável empacotado e a CLI WASI imprimiram o mesmo exemplo no smoke do modo rápido. Granite (`build/audit/modos/granite-rapido.txt`) · WASI (`build/audit/modos/wasi-rapido.txt`)
- Arquivos inválidos, incluindo NUL, cabeçalho ilegível, truncamento, caracteres de controle e quebra da cerca de código, foram testados nos dois modos. O rápido mantém a validação dos exemplos exibidos e dispensa o cruzamento de radicais de busca que ele não indexa.

Os manifestos e scripts locais ficam em `build/audit/modos/`. A sonda pareada usa a lista nominal fixada no relatório de carga anterior. Os resultados de qualidade medem correspondência de página e fonte, exemplos quando previstos no oráculo e recusas. Um teste negativo obrigatório que se encerra com código 2 é uma recusa esperada. [Casos e código de saída](https://smolmoe-c99.aldeia-viva.com.br/manuais/)

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/modos-de-busca/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/RELATORIO-MODOS-MANUAIS.md)
