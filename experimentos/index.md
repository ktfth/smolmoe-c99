# Testes locais

Reproduza o benchmark de consulta dos manuais e compare mudanças de recuperação sem carregar os pesos.

> **Desenvolvimento e pesquisa** · Esta página acompanha a branch main e pode incluir recursos posteriores à v0.6.0. [Como compilar](https://smolmoe-c99.aldeia-viva.com.br/compilacao/)

Use este procedimento para comparar alterações na busca dos manuais. O benchmark consulta a CLI com um catálogo local e registra a página, a fonte, o hash da saída e o status de cada processo. A consulta de referência funciona sem pesos e sem credenciais de API. O download inicial das fontes do catálogo é necessário quando elas ainda não estão no disco.

## Preparar e consultar

```sh
make
make manuais-todos
build/smolmoe --buscar-manual --manuais manuais/todos.smman \
  --prompt 'Como leio o conteúdo de um arquivo no PowerShell?'
build/smolmoe --buscar-manual --manuais manuais/todos.smman \
  --modo-manuais rapido --prompt 'git status'
```

O padrão é preciso. Use nomes explícitos quando houver um comando conhecido e inclua o sistema ou banco da tarefa quando for relevante. O modo rápido devolve um exemplo da página que reconhece: o mais próximo da pergunta ou, sem palavra em comum, o primeiro. Na consulta direta, o código 2 indica ausência de trecho. O retorno 1 indica problema de uso ou de catálogo.

## Congelar o experimento

1. Use uma cópia do catálogo para os dois binários. Guarde o hash do arquivo e a revisão usada para compilar cada versão.
2. Escreva as perguntas e a saída esperada antes de executar os binários. Defina quais páginas são equivalentes, a fonte obrigatória e as perguntas que devem ser recusadas.
3. Separe consultas por nome, tarefas com intenção, testes de exemplo e recusas. Use perguntas inéditas para verificar ajustes feitos depois de um erro.
4. Guarde o manifesto e os resultados brutos em pastas diferentes para cada braço. A ferramenta recusa reutilizar uma pasta com um manifesto diferente.

```sh
python3 scripts/manuais/benchmark-topicos.py \
  --binario build/smolmoe --catalogo manuais/todos.smman \
  --saida build/experimento/preciso

python3 scripts/manuais/benchmark-topicos.py \
  --binario build/smolmoe --catalogo manuais/todos.smman --modo rapido \
  --baseline-rapido /caminho/para/smolmoe-anterior \
  --saida build/experimento/rapido
```

O primeiro comando registra acertos, recusas e falhas operacionais. O segundo alterna a ordem de execução dos binários quando recebe a base e computa p50, p95 e p99. O tempo inclui iniciar a CLI e abrir o catálogo. Faça a medição de velocidade com os arquivos aquecidos e sem outra carga de benchmark na máquina. Os arquivos são `manifesto.jsonl`, `resultados.jsonl` e `resumo.json`. Use `--validacao-tarefas` ou `--validacao-exemplos` para rodar os conjuntos separados. Uma página incompatível aparece como erro de conteúdo. Um crash, timeout ou saída inválida faz o benchmark terminar com status de erro.

## Ler os resultados

- **Nome:** acerto exige página, fonte e formato da plataforma esperados. Observe casos em que o nome também é uma palavra do português.
- **Tarefa:** conte boas páginas, respostas erradas e recusas separadamente. Uma recusa pode ser preferível a devolver um comando de outro domínio. Uma recusa em caso coberto também custa cobertura.
- **Exemplo:** confirme se o trecho contém a operação pedida. A página pode estar certa e o primeiro exemplo pode fazer outra coisa. A rubrica por expressão regular verifica características explícitas, e a auditoria registra suas limitações.
- **Recusa:** verifique saída vazia e código 2. Um erro do processo nunca conta como recusa correta.
- **Velocidade:** compare p95 e taxa de acerto no rápido. Use o mesmo catálogo e as mesmas perguntas. Na dúvida, repita a comparação pareada.

A primeira regra de aceitação é zero falhas operacionais. Para uma troca de estratégia, exija também que o preciso melhore nas tarefas ou recusas sem perda material nas consultas por nome e que o rápido preserve sua relevância nominal. Registre regressões do exemplo mesmo quando a página continuar correta.

## Adaptar à mão

Adicione uma página própria em `scripts/manuais/proprios/<plataforma>/`, com título, descrição e exemplos de uma linha no formato tldr. Use nomes de página específicos para evitar colisões com palavras comuns. A página `smolmoe-benchmark` é um exemplo consultável.

Depois que as fontes estiverem disponíveis, gere o arquivo local sem download:

```sh
bun scripts/manuais/todos.ts downloads/tldr downloads/manuais manuais/todos.smman --sem-baixar
build/smolmoe --buscar-manual --manuais manuais/todos.smman --prompt smolmoe-benchmark
```

Para ajustar a priorização, mantenha os tópicos e suas famílias de páginas em `src/tldr_topics.inc`, recompile e adicione consultas de regressão. Edite `tests/evals/topicos/tarefas.tsv` para incluir formulações com o mesmo objetivo e `recusas.txt` para incluir termos ambíguos ou pedidos fora do catálogo. Para exigir um elemento do exemplo, acrescente a expressão esperada a `exemplos.tsv`. Use um corpus de validação separado para medir o efeito.

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/experimentos/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/EXPERIMENTACAO-LOCAL.md)
