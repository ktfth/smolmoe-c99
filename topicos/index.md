# Busca por tópico

Veja como a recuperação de manuais por assunto foi avaliada com perguntas em português.

> **Desenvolvimento e pesquisa** · Esta página acompanha a branch main e pode incluir recursos posteriores à v0.6.0. [Como compilar](https://smolmoe-c99.aldeia-viva.com.br/compilacao/)

26 de dezembro de 2026 · Apple M1 Pro · execução local

## Alterações

O modo preciso usa o tópico para limitar a busca por tarefa quando a pergunta oferece evidência suficiente. A seleção respeita a plataforma, o comando citado e as intenções específicas reconhecidas. Os grupos estão em `src/tldr_topics.inc` e incluem arquivos e texto, armazenamento, compactação, processos e sistema, controle de versão e bancos de dados. Os catálogos continuam no mesmo formato e uma consulta direta continua sem carregar pesos.

O modo rápido procura a página pelo nome. Dentro da página, ordena os exemplos com os radicais presentes na pergunta e no glossário, com um limite de trabalho por consulta. O primeiro exemplo prevalece em empate e quando não há evidência. Assim é possível melhorar o trecho exibido mantendo a busca nominal e o carregamento leve.

A configuração e o benchmark ficam no projeto. A consulta, as avaliações e a regeneração a partir de fontes em cache não fazem inferência na nuvem. A página própria `smolmoe-benchmark` foi adicionada ao catálogo ampliado e contém os comandos para rodar o experimento. [Manual de experimentação local](https://smolmoe-c99.aldeia-viva.com.br/experimentos/)

## Experimento

O manifesto principal tem **2.106 perguntas distintas** inexistentes nos manifestos das baterias anteriores. São 1.850 páginas por nome, 144 pedidos por tarefa, 100 casos sem página esperada e 12 que pedem um exemplo específico. As tarefas incluem formulações da mesma família, então o total não representa 2.106 intenções independentes. A base é o binário da rodada anterior, em `56de209` com as mudanças locais anteriores preservadas no patch da base (`build/audit/topicos/antes.patch`). Para atribuir o efeito ao código, o novo manual ficou fora do catálogo congelado usado na comparação. Os resumos JSON estão versionados. Os arquivos brutos da medição ficam em `build/audit/topicos/` na máquina de teste. O catálogo das comparações tem SHA-256 `63c54b424c782b286e8fd7c922fb47e67eacb8caee9e3cb0fcf7c98643d85f01`. [Dados](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/tests/evals/topicos) · Manifesto congelado (`build/audit/topicos/base/manifesto.jsonl`)

Na primeira rodada, o filtro de tópicos e os ajustes iniciais tiveram efeito maior sobre falsos positivos que sobre cobertura. Os acertos de tarefa passaram de **86/144 para 87/144**, e as recusas corretas de **88/100 para 97/100**, sem perder casos já corretos. O diagnóstico mostrou que citar “Git” como contexto ainda levava à página genérica em todas as 16 tarefas Git. Também havia consultas de leitura que caíam em páginas de administração do banco certo. A rodada seguinte ajustou a distinção entre contexto e operação. [Antes](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/resultados/topicos-manuais/preciso-antes.json) · [Primeira rodada por tópico](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/resultados/topicos-manuais/preciso-primeira-rodada.json)

| Métrica no padrão preciso | Antes | Atual |
| --- | ---: | ---: |
| Página, fonte e formato na consulta por nome | 1.850/1.850 | 1.850/1.850 |
| Página correta por tarefa | 86/144 | 108/144 |
| Recusa correta fora da cobertura | 88/100 | 97/100 |
| Exemplo específico encontrado | 9/12 | 9/12 |
| Falha operacional | 0 | 0 |

Na comparação caso a caso, o preciso ganhou 31 acertos e preservou todos os acertos anteriores. Das 36 tarefas ainda incorretas, 8 foram recusadas e 28 devolveram uma página diferente da esperada. No conjunto separado de 36 tarefas por ação e objeto, a pontuação passou de **1/36 para 22/36**. Esse conjunto testa as famílias escolhidas a partir dos erros da primeira rodada. Ele ajuda a detectar sobreajuste às frases originais, mas a concentração nesses temas limita a generalização. [Resultado final](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/resultados/topicos-manuais/preciso-final.json) · [Validação extra](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/resultados/topicos-manuais/preciso-validacao-final.json)

## Modo rápido

A latência é critério de avaliação apenas no rápido. O benchmark alterna base e candidato para a mesma consulta, usando o mesmo catálogo, e mede o processo completo com arquivos aquecidos. O limite prático de degradação do p95 é o maior entre 5% e 1 ms. A métrica principal de velocidade usa as 1.850 consultas nominais, alinhadas ao uso do modo. A qualidade nominal exige página, fonte e formato. A qualidade do exemplo pede correspondência com um padrão explícito e aparece como métrica separada.

| Métrica no rápido | Antes | Atual |
| --- | ---: | ---: |
| Página, fonte e formato na consulta por nome | 1.850/1.850 | 1.850/1.850 |
| Exemplo específico encontrado | 2/12 | 7/12 |
| Exemplo no conjunto separado | 1/14 | 9/14 |
| Recusa correta fora da cobertura | 88/100 | 88/100 |
| Latência nominal p50 | 11,907 ms | 12,220 ms |
| Latência nominal p95 | 12,194 ms | 12,490 ms |
| Latência nominal p99 | 12,473 ms | 12,837 ms |

O p95 nominal subiu **0,296 ms (+2,43%)**, dentro do limite. Uma medição anterior da mesma estratégia observou aumento de 0,350 ms (+2,86%). Os dois braços finais tiveram zero falhas operacionais. No grupo de consultas por tarefa, o rápido fez 3/144 acertos e deixou 120/144 sem trecho nos dois braços. Para uma consulta por intenção, mantenha o padrão preciso. [Comparação pareada](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/resultados/topicos-manuais/rapido-pareado.json) · [Validação de exemplos](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/resultados/topicos-manuais/rapido-validacao-pareada.json)

## O que ficou claro e o que medir depois

1. **Domínio certo ainda deixa várias páginas possíveis.** Plataforma e tópico restringem os candidatos. Para operações conhecidas, como estado da árvore de trabalho Git ou leitura de linhas de uma tabela, a combinação ação e objeto oferece um sinal mais forte.
2. **A página certa pode trazer o exemplo errado.** O rápido antigo acertava a navegação por nome e frequentemente retornava um exemplo de outra ação. Uma segunda etapa limitada à página melhora esse ponto com custo de busca baixo.
3. **Recusar e recuperar devem ter contagens separadas.** Frases comuns que parecem comandos alimentam falsos positivos. Tópicos muito estreitos têm o efeito oposto. Novas contribuições devem medir ambas as taxas, usar consultas não empregadas no ajuste e testar exemplos para os quais uma edição ou plataforma específica importa.

A próxima rodada de precisão deve priorizar os **28 resultados incorretos com página emitida**. Na validação adicional, expressões como “diretório de trabalho”, “plano que uma consulta vai usar” e “estado atual dos serviços pelo PowerShell” ainda selecionaram páginas inadequadas ou terminaram sem trecho. Vale medir um vocabulário editável de sinônimos por ação e objeto, usar a menção de plataforma como evidência de recuperação e avaliar um limiar de confiança para recusar candidatos empatados. O critério para aceitar esse ajuste é reduzir páginas erradas com o mínimo de aumento nas recusas de tarefas que têm resposta no catálogo.

## Verificação das compilações

A suíte unitária C passou. Os sete arquivos da integração de manuais, desktop, empacotamento e Granite somaram **137 testes aprovados**, incluindo o Granite com os pesos presentes no ambiente. Os três arquivos focados em recuperação e catálogo somaram **93 testes aprovados** em um binário com AddressSanitizer e UndefinedBehaviorSanitizer. A primeira execução da suíte detectou que a fixture nova declarava a versão 1 do catálogo para páginas PostgreSQL. A fixture passou para a versão 2 e as expectativas originais passaram na nova execução. C (`build/audit/topicos/testes-c-final.log`) · Integração (`build/audit/topicos/testes-bun-verificados.log`) · Sanitizadores (`build/audit/topicos/testes-asan-verificados.log`)

CLI, desktop, WASI e WebAssembly para navegador compilaram em macOS. O catálogo local ampliado tem **10.163 páginas**. Consultar `smolmoe-benchmark` no executável nativo e no WASI gerou saídas idênticas. As métricas de consulta medem a CLI em macOS. Saída de exemplo (`build/audit/topicos/manual-consulta-final.txt`)

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/topicos/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/RELATORIO-TOPICOS-MANUAIS.md)
