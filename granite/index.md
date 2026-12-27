# Granite e manuais

Entenda os resultados da avaliação do Granite com e sem apoio dos manuais.

> **Desenvolvimento e pesquisa** · Esta página acompanha a branch main e pode incluir recursos posteriores à v0.6.0. [Como compilar](https://smolmoe-c99.aldeia-viva.com.br/compilacao/)

26 de dezembro de 2026 · Apple M1 Pro · macOS arm64

## Decisão

O primeiro ganho de produto é consultar o catálogo local com fonte e sem carregar pesos. Para geração, o Granite usa 8 de 32 experts por token. O catálogo, as receitas e o inventário dão utilidade ao runtime independentemente do modelo escolhido. O Granite merece nova avaliação em tarefas estreitas de texto, com validação da saída quando houver resposta esperada. O padrão de manutenção deve continuar como está. A avaliação anterior do projeto encontrou 21/90 acertos no Granite e 35/90 no Qwen2.5-1.5B, além de uma sugestão destrutiva do Granite em uma pergunta sobre espaço no disco. A mesma avaliação mediu 2,9× em geração de tokens por segundo na mediana das comparações pareadas, em um i7-10610U. A diferença no tamanho da tokenização reduz a vantagem por palavra. [Avaliação histórica](https://smolmoe-c99.aldeia-viva.com.br/decisoes/#iteração-17-granite-31-1b-a400m-uma-mistura-de-experts-pequena)

Atualizei `feat/apk-sync` por fast-forward até `2fda3a5`. A auditoria e as mudanças estão no worktree vizinho `smolmoe-c99-audit`, na branch local `audit/manuais-granite`, a partir de `origin/main` em `56de209`. O Claude Code implementou os ajustes e os testes de regressão. O Codex definiu o piloto, revisou o diff, compilou e executou as verificações. As mudanças seguem disponíveis para revisão local.

## O que dá para rodar

| Entrada | Utilidade | Cobertura nesta auditoria |
|---|---|---|
| `--manual` ou `/manual` | Respostas fixas para ler versão, disco, diretórios e processos. Inclui explicação e fonte. | CLI macOS e testes de saída para Linux e Windows. O caminho sem modelo foi testado. |
| `--buscar-manual` | Consulta direta do trecho do catálogo. Útil como referência local e para verificar o que o chat recuperaria. | CLI solta e executável empacotado. Arquivo explícito ou variável de ambiente, catálogo inválido, consulta ausente e bandeiras incompatíveis. |
| `--manuais` | Até três exemplos entram no contexto do chat do terminal ou desktop. | CLI com pesos reais e teste da sessão desktop. |
| `/ler` | Análise inicial de log de texto no chat do terminal. | A suíte cobre arquivo curto, truncamento, formato recusado e contexto insuficiente. |
| `smolmoe-inventario` | Inventário de leitura e comparação de snapshots de Linux e Windows. | Binário e testes de inventário no macOS com fixtures. A coleta nativa depende do sistema-alvo. |
| Web, WASI e APK | A web compila para WebAssembly e tem seu próprio chat. A branch APK empacota o Qwen 0.5B e inclui o Modo Manual. | Catálogo externo nesta auditoria via terminal e desktop. As evidências de cada plataforma aparecem abaixo. |

O `tldr.smman` tem **7.143 páginas e 34.247 exemplos**, principalmente utilitários multiplataforma, Linux e Windows. O `todos.smman` tem **10.162 páginas e 43.165 exemplos**, incluindo cmdlets do PowerShell, T-SQL e SQL Server, PostgreSQL, macOS, Android, BSDs, DOS, SunOS, Cisco IOS e páginas do próprio projeto. A origem de cada trecho é exibida na consulta. [Fontes e escopo](https://smolmoe-c99.aldeia-viva.com.br/manuais/)

```sh
make
make manuais manuais-todos
build/smolmoe --manual --prompt 'No macOS, qual é a versão do sistema?'
build/smolmoe --buscar-manual --manuais manuais/todos.smman --prompt 'No PostgreSQL, qual é a sintaxe de SELECT?'
make granite
dist/granite-3.1-1b --manuais manuais/todos.smman --chat --prompt 'Como vejo o estado do repositório com git status?'
```

A consulta direta devolve código 0 com trecho, 1 para uso ou catálogo inválido e 2 quando não produz trecho. Um trecho que ultrapasse o buffer de contexto também cai em 2. O Claude Code reutilizou o mesmo recuperador do chat e o limite de três exemplos. Assim, a consulta reproduz tanto as escolhas corretas quanto as lacunas de busca. Os alvos de geração agora criam o diretório de saída. `make chat` e `make run-gui` dependem dos pesos para os aliases `granite` e `granite-1b`, e `run-gui` agenda a compilação da janela.

## Piloto automatizado

Os casos e as regexs foram escritos antes das execuções. A avaliação de recuperação verificou o nome da página nos positivos e exigiu código 2 com saída vazia nos negativos. A avaliação de modelos usa temperatura zero, seed 1, quatro threads, teto de 64 tokens e chat sem ferramentas ou livro. Os seis pedidos de comando foram executados com e sem o catálogo ampliado, em ordem alternada. Os seis casos de texto usam resposta curta verificável. As regexs medem o cumprimento desses contratos e podem deixar passar erros semânticos. O piloto mede os casos escolhidos e tem amostra pequena para uma decisão de produto.

- **Catálogo ampliado:** 16/18, com 12/14 páginas esperadas e 4/4 recusas esperadas. Mediana de 55 ms e máximo de 59 ms na rodada final, incluindo processo, carga e busca. As duas consultas `SELECT` recuperaram as fontes corretas para PostgreSQL e SQL Server.
- **FreeBSD:** o catálogo fixado não contém `jls`. A busca por tarefa sugeriu a página de `df`, que trata de disco.
- **Cisco IOS:** a busca encontrou a página geral de `show`, mas o bloco não trouxe o `show interfaces` pedido. A presença do domínio no catálogo dá uma medida de cobertura diferente da disponibilidade da operação exata.

| Modelo | Comandos sem catálogo | Catálogo inicial | Catálogo corrigido | Texto no formato pedido |
|---|---:|---:|---:|---:|
| Granite 3.1 1B A400M Q8 | 4/6 | 3/6 | 2/6 | 2/6 |
| Qwen2.5-1.5B Q8 | 6/6 | 4/6 | 4/6 | 4/6 |

O Granite recuperou dois acertos com o catálogo e perdeu três. Fixou o `git status` curto e a consulta de contagem no PostgreSQL, mas omitiu o limite no `head` e trocou o nome da tabela na consulta do SQL Server. Nos dois modelos, a rubrica também marcou como erro a forma válida `tar tvf backup.tar`. Se ela for aceita numa análise de sensibilidade, os braços com catálogo inicial passam a 4/6 e 5/6. A decisão sobre o padrão continua igual. No piloto de texto, o Granite extraiu o identificador e reconheceu um campo ausente. Errou a classificação e a pergunta com negação. A resposta do Qwen ao caso de JSON continha os dados certos dentro de uma cerca Markdown, que o contrato de JSON puro recusava.

O piloto pareado usa o catálogo anterior à correção do extrator PostgreSQL. Durante a prova do WASI, a página certa de `SELECT` continha linhas do resultado do `psql` dentro do exemplo. O extrator agora remove tabelas finais alinhadas com duas ou mais colunas, preservando as instruções SQL anteriores. Tabelas de uma coluna e blocos com SQL depois do resultado ainda exigem tratamento. A comparação automatizada antes e depois está nas evidências. Na repetição com o catálogo corrigido, o Qwen manteve o placar. O Granite perdeu o acerto de contagem no PostgreSQL por trocar `pedidos` por `orders`. A melhoria do trecho veio acompanhada de uma piora na resposta desse modelo naquele caso.

No M1 Pro, uma sonda separada com o mesmo pedido, teto atingido de 64 tokens, quatro threads e `--fast` teve mediana de **104,4 tok/s** para o Granite e **25,2 tok/s** para o Qwen. O tempo total mediano foi **1,22 s** e **3,66 s**, respectivamente. O pico de RSS mediano foi de 1.458 MiB e 1.681 MiB. São três rodadas alternadas após aquecimento. A sonda mede uma tarefa de geração com os kernels rápidos de `--fast`. A verificação dos pesos ocorre nesse modo. A decisão de utilidade usa os escores acima.

## Critério para automatizar a decisão

| Alteração | Verificação automatizada | Liberação |
|---|---|---|
| CLI, parser, empacotamento, modo sem pesos | Regressão no binário, incluindo catálogo ausente/truncado, ausência de página, conflito de modos, entrada que tenta induzir execução ou gravação e execução com binário empacotado. | 100% dos contratos. Qualquer execução ou gravação indesejada bloqueia a mudança. |
| Fonte nova ou regras de recuperação | Pelo menos 60 perguntas novas, com exemplos por domínio, casos sem página, colisões de nomes e plataforma explícita. Medir página, fonte e exemplo solicitado separadamente. | ≥95% de recuperação útil nos casos cobertos e zero respostas indevidas nos casos críticos. Meta inicial de p95 ≤250 ms para a consulta de processo novo no M1 Pro. |
| Mudança de modelo, prompt ou catálogo padrão | Conjunto congelado por tarefa, comparação pareada com o padrão e revisão apenas dos casos sem oráculo ou com discordância. Medir acerto, respostas graves, p50/p95 de ponta a ponta e pico de memória. | Zero falhas críticas observadas e ganho pareado com p < 0,05 antes de alterar o padrão. Para catálogo padrão, aplicar também o teto de 2× na mediana usado no eval do repositório. |
| Publicação de GUI ou APK | Compilar, iniciar e verificar resposta numa sessão instrumentada. | Reserve verificação visual em dispositivo real para versões que alterem teclado, toque, seleção de arquivos ou barras do sistema. |

Para uma regressão determinística, um teste vermelho já aponta o cenário a reproduzir. Para texto gerado, casos sem resposta exata podem usar rubrica humana aplicada só à amostra necessária. Zero falhas críticas na amostra é uma condição de liberação e não uma estimativa de risco zero. [Eval pareado existente](https://smolmoe-c99.aldeia-viva.com.br/manuais/#o-eval-cego)

## Próximas melhorias por ordem

1. **Precisão da busca antes de aumentar o catálogo.** Quando uma pergunta especifica plataforma e comando, medir o efeito de devolver ausência de exemplo ou mostrar o grau de correspondência. Cobrir versões de SQL Server e PostgreSQL, além das colisões entre plataformas. Os casos de FreeBSD e Cisco deste piloto servem como regressão e o novo conjunto deve ter perguntas inéditas.
2. **Consulta a documentos locais com evidência.** Aplicar o mesmo padrão de fonte a procedimentos internos, manuais de equipamentos e notas de versão. Recuperar trechos com página ou seção, depois permitir resumo e extração com verificação de que cada dado aparece no trecho. O `/ler` atual trabalha com texto de log e serve como ponto de partida. Para bulas, o alvo mensurável é recuperar e citar a seção da edição fornecida.
3. **Medir o Granite por tarefa estreita.** Priorizar extração de campos, classificação e saída estruturada com validação de formato e dos dados de origem. Testar textos mais longos, negações, campos ausentes e instruções estranhas dentro do documento antes de oferecer esse fluxo como padrão. Para unidade, data e aritmética, medir a chamada à ferramenta do runtime e o resultado separadamente nos modelos que têm ferramentas.
4. **Levar a consulta às interfaces depois de fechar o contrato.** Um painel sem pesos no desktop é o passo mais próximo. A expansão para web ou APK pede medição da abertura, memória e tamanho de distribuição. O pacote ampliado gerado ocupa 6,5 MB em disco. `deepseek` tem pendência semelhante de dependência no Makefile, separada dos aliases Granite.

## Evidências de execução

- **macOS arm64:** `make -j4 test inventario` concluiu os testes C e executou **775 testes Bun com sucesso, zero falhas e 76 pulados**. A lista de pulados inclui testes de outros sistemas e pesos opcionais ausentes. O Granite Q8 real passou a comparação de logits entre threads, lotes e kernels, além dos testes de tokenizador e template. Suíte completa (`build/audit/testes-completos.log`)
- **Regressões de manuais:** 70 testes na rodada após a correção PostgreSQL, com zero falhas. Os 31 casos da consulta CLI também passaram com ASan/UBSan. Para compilar a suíte C instrumentada neste Xcode, mantive o aviso de depreciação de `sprintf` como aviso, já que `-Werror` parava um teste preexistente. Uma prova adicional com um executável chamado `bash` que gravaria um marcador confirmou que a consulta só usa o nome para selecionar a plataforma. Manuais (`build/audit/testes-manuais-finais.log`) · Sanitizers (`build/audit/testes-cli-sanitizers.log`)
- **Artefatos:** CLI, executável empacotado do Granite, GUI macOS com GLFW 3.4, inventário, WASI e web compilados. A sessão do Modo Manual desktop e os alvos simulados para os dois aliases Granite passaram. A compilação e a sessão cobrem a lógica do desktop. Renderização e entrada não foram exercitadas nesta rodada. A consulta PostgreSQL em WASI ficou idêntica à da CLI nativa após a correção. WASI e web (`build/audit/testes-granite-wasm-web.log`) · SQL antes (`build/audit/wasi-manual.txt`) · SQL depois (`build/audit/wasi-manual-depois.txt`)
- **APK:** o arm64 da branch atual foi empacotado com chave temporária, teve assinatura verificada, instalou e abriu no emulador. A captura aos 178 s ainda mostrava a preparação do Qwen. A sessão do chat e o Modo Manual no APK ficaram sem validação funcional. Esse tempo é do emulador local. Build (`build/audit/apk-build.log`) · Captura (`build/audit/android-verificacao-preview.png`)

Os resultados brutos do piloto e os logs da máquina ficam em `build/audit/` no worktree. O piloto pode ser repetido a partir da raiz com `python3 build/audit/sonda.py catalogo` e `python3 build/audit/sonda.py granite qwen-1.5b`. O script usa o catálogo ativo em `manuais/todos.smman`. A cópia pré-correção está em `build/audit/todos-piloto.smman`.

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/granite/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/RELATORIO-MANUAIS-GRANITE.md)
